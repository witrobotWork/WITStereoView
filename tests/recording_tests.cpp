#include "videorecorder.h"
#include "videoview.h"
#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QThread>
#include <QtEndian>
#include <QMediaPlayer>
#include <QVideoSink>
#include <QFontDatabase>
#include <QPainter>
#include <iostream>
#include <stdexcept>
#include <functional>

namespace {
int checks=0;
void expect(bool value,const char *why){++checks;if(!value)throw std::runtime_error(why);}
QByteArray read(const QString &path){QFile f(path);expect(f.open(QIODevice::ReadOnly),"open recording output");return f.readAll();}
void wait(VideoRecorder &recorder){QElapsedTimer t;t.start();while(recorder.state().active&&t.elapsed()<10000)QThread::msleep(1);expect(!recorder.state().active,"writer finishes asynchronously");}
QByteArray jpeg(int index,QSize size={64,32}) {
    QImage image(size,QImage::Format_RGB32);image.fill(QColor::fromHsv(index%360,200,220));
    QByteArray bytes;QBuffer buffer(&bytes);buffer.open(QIODevice::WriteOnly);expect(image.save(&buffer,"JPG"),"make real JPEG");
    const auto part="seq="+QByteArray::number(index)+" utc=2026-12-01 00:00:00.123456";
    QByteArray app=QByteArray::fromHex("ffe0");char n[2];qToBigEndian<quint16>(quint16(part.size()+2),n);app.append(n,2);app+=part;
    bytes.insert(2,app);return bytes;
}
QStringList parseCsv(const QByteArray &line) {
    QStringList fields;QString field;bool quoted=false;
    for(char c:line){if(c=='"')quoted=!quoted;else if(c==','&&!quoted){fields<<field;field.clear();}else if(c!='\r'&&c!='\n')field+=QLatin1Char(c);}fields<<field;return fields;
}
quint32 u32(const QByteArray &b,int at){expect(at>=0&&at+4<=b.size(),"RIFF field bounds");return qFromLittleEndian<quint32>(b.constData()+at);}
void filesAndIndices() {
    QTemporaryDir temp;expect(temp.isValid(),"temporary recording dataset");VideoRecorder recorder;VideoRecorder::Options o;
    o.directory=temp.path();o.size={64,32};o.startNs=Protocol::monotonicNs();o.segmentBytes=4096;
    expect(recorder.start(o),"start writer");QVector<QByteArray> original;
    constexpr int count=240;
    for(int i=0;i<count;++i){auto b=jpeg(i);original.append(b);auto m=Protocol::jpegMetadata(b);m.localIndex=i+1;m.captureSession=7;
        m.asciiUnixUs=1796083200000000LL+i*16667;m.receivedNs=o.startNs+i*16667000LL+1000000;recorder.submit(b,m);}
    recorder.stop(o.startNs+4001000000LL);wait(recorder);const auto state=recorder.state();
    expect(state.error.isEmpty()&&state.written==count&&state.indexed==count&&state.dropped==0,"every input has video and timestamp row");
    expect(state.segments>1&&state.json()["complete"].toBool(),"segmented recording finalized successfully");
    const auto rows=read(temp.filePath("video_frames.csv")).split('\n');expect(rows.size()==count+2,"one timestamp row per video frame");
    expect(read(temp.filePath("camera_frames.csv"))==read(temp.filePath("video_frames.csv")),"legacy metadata filename retains full frame mapping");
    const auto headers=read(temp.filePath("camera_headers.jsonl")).split('\n');expect(headers.size()==count+1,"full-rate raw camera metadata");
    QMap<QString,QVector<QByteArray>> samples;int total=0;
    for(const auto &name:QDir(temp.path()).entryList({"video_*.avi"},QDir::Files,QDir::Name)) {
        const auto bytes=read(temp.filePath(name));expect(bytes.startsWith("RIFF")&&bytes.mid(8,4)=="AVI ","AVI container signature");
        expect(u32(bytes,4)==quint32(bytes.size()-8),"final RIFF length");int movi=-1,moviEnd=-1,idx=-1,avih=-1,strh=-1;
        // Walk independent RIFF chunk boundaries; never scan JPEG contents for
        // container markers, which can occur inside original APP0 payloads.
        std::function<void(int,int)> walk=[&](int start,int end){for(int at=start;at+8<=end;){const int length=int(u32(bytes,at+4));expect(length>=0&&at+8+length<=end,"chunk contained in its parent");
            const auto kind=bytes.mid(at,4);if(kind=="LIST"){
                if(bytes.mid(at+8,4)=="movi"){movi=at+8;moviEnd=at+8+length;}else walk(at+12,at+8+length);
            }else if(kind=="idx1")idx=at;else if(kind=="avih")avih=at+8;else if(kind=="strh")strh=at+8;
            at+=8+length+(length&1);}};
        walk(12,bytes.size());expect(movi>=0&&idx>=0&&avih>=0&&strh>=0,"AVI stream, movie and index chunks exist");
        QVector<int> offsets;for(int at=movi+4;at+8<=moviEnd;){expect(bytes.mid(at,4)=="00dc","one compressed-video stream");const int n=int(u32(bytes,at+4));
            const auto image=bytes.mid(at+8,n);expect(!QImage::fromData(image,"JPG").isNull(),"each saved frame independently decodes");
            offsets.append(at-movi);samples[name].append(image);at+=8+n+(n&1);}
        expect(u32(bytes,avih+16)==quint32(offsets.size())&&u32(bytes,strh+32)==quint32(offsets.size()),"AVI frame counts match saved chunks");
        expect(u32(bytes,idx+4)==quint32(offsets.size()*16),"index entry count");
        for(int i=0;i<offsets.size();++i){expect(u32(bytes,idx+8+i*16+8)==quint32(offsets[i]),"seek index points to exact original frame");}
        total+=offsets.size();
    }
    expect(total==count,"all segmented files preserve global frame count");
    for(int i=0;i<count;++i){const auto row=parseCsv(rows[i+1]);expect(row.size()==13,"frame CSV schema");
        expect(row[0].toInt()==i&&row[5].toInt()==i+1&&row[6].toInt()==i,"file/global/device indices correspond");
        expect(samples[row[1]][row[2].toInt()]==original[i],"saved JPEG and APP0 are byte-for-byte identical");
        const auto meta=QJsonDocument::fromJson(headers[i]).object();expect(meta["video_file"].toString()==row[1]&&meta["local_receive_index"].toInt()==i+1,"raw header shares video frame identity");}
    const auto fps=read(temp.filePath("fps_per_second.csv"));expect(fps.contains("host_monotonic")&&fps.contains("device_utc"),"both per-second clock domains exported");
    int saved=0;for(const auto &line:fps.split('\n'))if(line.startsWith("host_monotonic,"))saved+=parseCsv(line)[5].toInt();
    expect(saved==count,"per-second saved counts sum to actual movie frames");
    const auto summary=QJsonDocument::fromJson(read(temp.filePath("video_summary.json"))).object();expect(summary["complete"].toBool(),"persisted completion flag");
    // Exercise an independent demuxer/decoder, not just our RIFF inspection.
    QVideoSink sink;QMediaPlayer player;int decoded=0;
    QObject::connect(&sink,&QVideoSink::videoFrameChanged,[&](const QVideoFrame &frame){if(frame.isValid())++decoded;});
    player.setVideoSink(&sink);player.setSource(QUrl::fromLocalFile(temp.filePath("video_0001.avi")));player.play();
    QElapsedTimer playback;playback.start();
    while(decoded==0&&player.error()==QMediaPlayer::NoError&&playback.elapsed()<5000){QApplication::processEvents();QThread::msleep(1);}
    expect(decoded>0&&player.error()==QMediaPlayer::NoError,"Qt Multimedia plays the generated AVI through its own demuxer");player.stop();
}
void failures() {
    QTemporaryDir temp;VideoRecorder recorder;VideoRecorder::Options o;o.directory=temp.filePath("overflow");o.size={64,32};o.startNs=Protocol::monotonicNs();o.queueBytes=1024;
    expect(recorder.start(o),"start overflow test");auto b=jpeg(3);b.append(QByteArray(2048,'x'));auto m=Protocol::jpegMetadata(b);m.receivedNs=o.startNs+1;m.captureSession=1;
    recorder.submit(b,m);wait(recorder);expect(recorder.state().dropped==1&&!recorder.state().error.isEmpty()&&!recorder.state().json()["complete"].toBool(),"overflow stops and reports incomplete recording");
    const auto blocked=temp.filePath("not-a-directory");QFile f(blocked);expect(f.open(QIODevice::WriteOnly),"create invalid destination");f.write("x");f.close();
    o.directory=blocked;o.queueBytes=128*1024;expect(recorder.start(o),"writer start does not perform GUI-thread I/O");wait(recorder);
    expect(!recorder.state().error.isEmpty(),"asynchronous open failure is observable");
}
void fittedPreview() {
    QImage source(400,100,QImage::Format_RGB32);source.fill(Qt::red);
    {QPainter painter(&source);painter.fillRect(200,0,200,100,Qt::green);}
    const QVideoFrame frame(source);VideoView view("fit check");view.resize(800,500);
    view.setFrameInfo("Frame 123\n2026-12-01 00:00:00.123456Z");
    view.setFrame(frame,0,false,false);view.show();QApplication::processEvents();
    const auto picture=view.grab().toImage();
    const auto target=view.imageRect();
    expect(qAbs(target.width()/target.height()-2)<1e-6,"eye retains its original aspect ratio");
    expect(view.sourceRect()==QRectF(0,0,200,100),"preview uses the whole eye rather than a cropped source rectangle");
    for(const auto offset:{QPointF(.02,.02),QPointF(.98,.02),QPointF(.02,.98),QPointF(.98,.98)}) {
        const QPointF point(target.x()+target.width()*offset.x(),target.y()+target.height()*offset.y());
        const auto pixel=picture.pixelColor(int(point.x()*picture.devicePixelRatio()),int(point.y()*picture.devicePixelRatio()));
        expect(pixel.red()>200&&pixel.green()<30,"all image corners stay visible outside metadata and FPS");
    }
    const auto viewport=view.viewportRect();
    const QPointF unused=target.left()-viewport.left()>2?
        QPointF(viewport.left()+1,viewport.center().y()):QPointF(viewport.center().x(),viewport.top()+1);
    expect(picture.pixelColor(int(unused.x()*picture.devicePixelRatio()),int(unused.y()*picture.devicePixelRatio())).red()<100,
        "unused viewport has dark letterboxing");
    view.setFrame(frame,0,true,false);const auto swapped=view.grab().toImage();
    expect(swapped.pixelColor(400*swapped.devicePixelRatio(),250*swapped.devicePixelRatio()).green()>200,"fit preview preserves eye selection and swap");
    expect(frame.toImage()==source,"preview scale/metadata never modifies original frame pixels");
}
void overlay() {
    const auto bytes=jpeg(1,{640,360});const QVideoFrame frame(QImage::fromData(bytes,"JPG"));
    expect(frame.isValid(),"decoded JPEG creates a valid video frame for overlay check");
    QByteArray payload=QByteArray::fromHex("ffd8ffe0000850505331ffda");payload+=bytes.mid(2);
    expect(!QImage::fromData(payload,"JPG").isNull()&&Protocol::mjpgSampleComplete(payload),
        "real decodable JPEG containing FFDA in opaque APP0 passes guard");
    VideoView view("test");view.resize(800,500);view.setFrame(frame,-1,false,false);view.setFps(60);view.show();QApplication::processEvents();
    const auto at60=view.grab().toImage().copy();view.setFps(12.34);view.repaint();const auto at12=view.grab().toImage().copy();
    const auto images=qEnvironmentVariable("WIT_RECORDING_TEST_IMAGES");
    if(!images.isEmpty()){at60.save(QDir(images).filePath("fps60.png"));at12.save(QDir(images).filePath("fps12.png"));}
    expect(at60!=at12,"FPS overlay updates on the image");
    expect(QImage::fromData(bytes,"JPG")==frame.toImage(),"FPS overlay never modifies source pixels");view.clear();expect(view.fps()<0,"disconnect clears stale FPS");
}
}
int main(int argc,char **argv) {
    QApplication app(argc,argv);
    // Windows' offscreen platform does not enumerate system fonts. Explicitly
    // load a font so different digits produce different pixels in this check.
    const int font=QFontDatabase::addApplicationFont("C:/Windows/Fonts/arial.ttf");
    if(font>=0)app.setFont(QFont(QFontDatabase::applicationFontFamilies(font).first()));
    try{filesAndIndices();failures();fittedPreview();overlay();std::cout<<"PASS "<<checks<<" video recording assertions\n";return 0;}
    catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
}
