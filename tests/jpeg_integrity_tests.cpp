#include "jpegdecode.h"
#include "previewdecoder.h"
#include "protocols.h"
#include <QCoreApplication>
#include <QBuffer>
#include <QThread>
#include <QElapsedTimer>
#include <QFile>
#include <QDir>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool v,const char *message) {if(!v)throw std::runtime_error(message);}
QByteArray makeJpeg() {
    QImage image(768,216,QImage::Format_RGB32);
    for(int y=0;y<image.height();++y)for(int x=0;x<image.width();++x)
        image.setPixel(x,y,qRgb((x*5+y)%256,(x+y*3)%256,(x/3+y*7)%256));
    QByteArray data;QBuffer output(&data);output.open(QIODevice::WriteOnly);
    check(image.save(&output,"JPG",90),"encode fixture");return data;
}
template<class F> bool waitFor(F predicate) {
    QElapsedTimer timer;timer.start();
    while(timer.elapsed()<2000) {if(predicate())return true;QThread::msleep(2);}
    return false;
}
}
int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    try {
        const auto good=makeJpeg();auto partial=good.left(good.size()/2);
        if(uchar(partial.back())==0xff)partial.chop(1);
        partial+=QByteArray::fromHex("ffd9");
        check(Protocol::mjpgSampleComplete(partial),"partial entropy can have valid marker structure");
        check(!QImage::fromData(partial,"JPG").isNull(),"Qt tolerant decoder reproduces the failure mode");
        const auto rejected=decodeJpegStrict(partial);
        check(rejected.image.isNull()&&!rejected.error.isEmpty(),"partial entropy must not become a displayed image");
        check(decodeJpegStrict(good,{768,216},true).image.size()==QSize(384,108),"scaled preview dimensions");
        check(decodeJpegStrict(partial,{768,216},true).image.isNull(),"scaled decode also rejects truncated entropy");
        check(decodeJpegStrict(good,{384,108},true).image.isNull(),"scaled decode verifies native dimensions");
        const auto accepted=decodeJpegStrict(good,{768,216});
        check(!accepted.image.isNull()&&accepted.error.isEmpty()&&accepted.image.size()==QSize(768,216),"complete JPEG accepted");
        check(decodeJpegStrict(good,{384,216}).image.isNull(),"unexpected negotiated dimensions rejected");
        check(decodeJpegStrict(good.left(good.size()-2)).image.isNull(),"missing terminal EOI rejected");
        check(decodeJpegStrict("not a jpeg").image.isNull(),"invalid input fails safely");
        PreviewDecoder decoder;Protocol::FrameMetadata metadata;metadata.localIndex=1;metadata.captureSession=7;
        decoder.submit(good,metadata);
        check(waitFor([&]{quint64 id=0;decoder.latest(&id);return id==1;}),"initial valid image published");
        metadata.localIndex=2;decoder.submit(partial,metadata);
        check(waitFor([&]{return !decoder.error().isEmpty();}),"preview reports entropy rejection");
        quint64 id=0;decoder.latest(&id);check(id==1,"rejected image cannot replace last good image");
        const auto evidence=decoder.rejectedSamples();
        check(evidence.size()==1&&evidence[0].toObject().value("local_receive_index").toInt()==2,
              "failed JPEG evidence retains its own frame identity");
        check(QByteArray::fromHex(evidence[0].toObject().value("raw_hex").toString().toLatin1())==partial,
              "failed JPEG evidence retains original bytes");
        metadata.localIndex=3;decoder.submit(good,metadata);
        check(waitFor([&]{quint64 n=0;decoder.latest(&n);return n==3;}),"next good image recovers without reconnect");
        for(int cycle=0;cycle<40;++cycle) {
            decoder.clear();metadata.captureSession=quint64(cycle+8);metadata.localIndex=1;
            check(decoder.rejectedSamples().isEmpty(),"reopen clears preceding session fault evidence");
            decoder.submit(partial,metadata);
            check(waitFor([&]{return !decoder.error().isEmpty();}),"reopened session rejects partial first sample");
            check(!decoder.latest().isValid(),"no stale or partial image after reopen");
            metadata.localIndex=2;decoder.submit(good,metadata);
            check(waitFor([&]{quint64 n=0;decoder.latest(&n);return n==2;}),"good frame starts reopened session");
        }
        if(argc>1) {
            QDir dir(QString::fromLocal8Bit(argv[1]));
            for(const auto &name:dir.entryList({"real_frame_*.jpg"},QDir::Files)) {
                QFile input(dir.filePath(name));check(input.open(QIODevice::ReadOnly),"open real camera JPEG");
                const auto decoded=decodeJpegStrict(input.readAll());
                if(decoded.image.isNull())std::cerr<<name.toStdString()<<": "<<decoded.error.toStdString()<<'\n';
                check(!decoded.image.isNull(),"real recorded camera JPEG compatibility");
            }
            QFile file(dir.filePath("partial_entropy.jpg"));
            check(file.open(QIODevice::WriteOnly)&&file.write(partial)==partial.size(),"save reproducible bad fixture");
        }
        std::cout<<"PASS: strict entropy decode, dimensions, rejection/recovery and 40 reopened sessions\n";
    } catch(const std::exception &e) {std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
}
