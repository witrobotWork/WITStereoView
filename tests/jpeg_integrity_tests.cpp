#include "jpegdecode.h"
#include "previewdecoder.h"
#include "protocols.h"
#include <QCoreApplication>
#include <QBuffer>
#include <QThread>
#include <QElapsedTimer>
#include <QFile>
#include <QDir>
#include <QPainter>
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
QByteArray stereoFixture(int stripedHalf,bool partial=false) {
    QImage pixels(2560,720,QImage::Format_RGB32);
    pixels.fill(QColor(9,14,17));
    {
        QPainter painter(&pixels);
        painter.setPen(QPen(QColor(157,174,196),11));
        painter.drawLine(80,10,960,700);
        painter.drawLine(1370,50,2480,680);
    }
    if(stripedHalf>=0) {
        const int offset=stripedHalf*1280;
        for(int y=0;y<(partial?300:pixels.height());++y) {
            auto *row=reinterpret_cast<QRgb *>(pixels.scanLine(y))+offset;
            for(int x=0;x<1280;++x) {
                const int band=x/4;
                const int shade=((band*1237)^(band*11003>>5))&127;
                row[x]=qRgb(20+shade,40+shade,10+shade);
            }
        }
    }
    QByteArray data;QBuffer buffer(&data);buffer.open(QIODevice::WriteOnly);
    check(pixels.save(&buffer,"JPG",96),"encode stereo fixture");
    return data;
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
        const auto accepted=decodeJpegStrict(good,{768,216});
        check(!accepted.image.isNull()&&accepted.error.isEmpty()&&accepted.image.size()==QSize(768,216),"complete JPEG accepted");
        check(decodeJpegStrict(good,{384,216}).image.isNull(),"unexpected negotiated dimensions rejected");
        check(decodeJpegStrict(good.left(good.size()-2)).image.isNull(),"missing terminal EOI rejected");
        check(decodeJpegStrict("not a jpeg").image.isNull(),"invalid input fails safely");
        const auto padded=good+QByteArray(64,'\0');
        check(Protocol::mjpgSampleIssue(padded,{768,216}).isEmpty()&&decodeJpegStrict(padded,{768,216}).image.size()==QSize(768,216),
              "terminal zero padding is accepted with complete, strictly decoded data");
        check(Protocol::mjpgSampleIssue(good+good)=="data_after_eoi","two JPEGs in one sample are rejected");
        check(!Protocol::mjpgSampleIssue(good+"noise").isEmpty(),"other trailing data is rejected");
        check(!Protocol::mjpgSampleIssue(good.left(good.size()-2)+QByteArray(64,'\0')).isEmpty(),"padding cannot repair missing EOI");
        check(Protocol::mjpgSampleIssue(good,{768,217}).startsWith("jpeg_size_mismatch"),"SOF dimension mismatch is detected before decode");
        const QList<QSize> sizes={{3840,1080},{2560,720},{1280,7200},{640,472},{640,480},{1280,480},
            {1920,1092},{1920,1072},{1920,1080},{1920,1192},{1920,1200},{1280,712},{1280,720},{3840,1200}};
        for(const QSize size:sizes) {
            QImage pixels(size,QImage::Format_RGB32);
            pixels.fill(Qt::red);
            QByteArray input;QBuffer output(&input);output.open(QIODevice::WriteOnly);
            check(pixels.save(&output,"JPG",90),"encode tested camera dimensions");
            check(Protocol::mjpgSampleIssue(input,size).isEmpty(),"JPEG structure is accepted for tested dimensions");
            check(decodeJpegStrict(input,size).image.size()==size,"preview preserves all tested dimensions");
        }
        std::atomic<int> firstImages{0};
        PreviewDecoder decoder([&]{++firstImages;});Protocol::FrameMetadata metadata;metadata.localIndex=1;metadata.captureSession=7;
        decoder.setEnabled(false);
        decoder.submit(good,metadata);
        check(waitFor([&]{quint64 id=0;decoder.latest(&id);return id==1&&firstImages==1;}),
              "first image is validated even if the preview tab is inactive");
        decoder.setEnabled(true);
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
        check(waitFor([&]{return firstImages==41;}),"only one frame-ready notification per session");
        PreviewDecoder stereo;
        const auto submitStereo=[&](const QByteArray &sample,quint64 index) {
            metadata.localIndex=index;
            stereo.submit(sample,metadata,"MJPG",2560,720);
        };
        const auto visible=[&](quint64 expected) {
            return waitFor([&]{quint64 frame=0;return stereo.latest(&frame).isValid()&&frame==expected;});
        };
        const auto rejectedHalf=[&](int expected) {
            return waitFor([&]{return stereo.health().value("striped_eyes").toInt()==expected;});
        };
        const auto leftStripe=stereoFixture(0);
        const auto rightStripe=stereoFixture(1);
        check(Protocol::mjpgSampleComplete(rightStripe)&&!decodeJpegStrict(rightStripe,{2560,720}).image.isNull(),
              "stripe fixture is an otherwise valid MJPG sample");
        submitStereo(rightStripe,1);
        check(rejectedHalf(2)&&!stereo.latest().isValid(),"striped source right half cannot become the first preview");
        submitStereo(stereoFixture(-1),2);
        check(visible(2),"dark stereo with diagonals displays normally after a bad pair");
        submitStereo(leftStripe,3);
        check(rejectedHalf(1)&&visible(2),"source left stripes retain the last correct stereo pair");
        check(stereo.health().value("striped_since_ns").toInteger()>0&&
              stereo.rejectedSamples().last().toObject().value("striped_eyes").toInt()==1,
              "streak and raw evidence retain source-half identity");
        submitStereo(stereoFixture(0,true),4);
        check(visible(4)&&stereo.health().value("striped_since_ns").toInteger()==0,
              "local vertical texture is accepted and clears the continuous-fault timer");
        stereo.clear();
        check(!stereo.latest().isValid()&&stereo.health().value("stripe_rejections").toInt()==0,
              "stripe state and previous picture do not cross sessions");
        const auto retained=stereo.lastStripeEvidence();
        check(retained.jpeg==leftStripe&&retained.size==QSize(2560,720)&&retained.index==3&&
              retained.session==metadata.captureSession,"explicit export retains the original bad sample across reopening");
        if(argc>1) {
            QDir dir(QString::fromLocal8Bit(argv[1]));
            quint64 stereoIndex=10;
            for(const auto &name:dir.entryList({"real_frame_*.jpg"},QDir::Files)) {
                QFile input(dir.filePath(name));check(input.open(QIODevice::ReadOnly),"open real camera JPEG");
                const auto original=input.readAll();
                check(Protocol::mjpgSampleComplete(original),"real recorded camera JPEG structure");
                const auto decoded=decodeJpegStrict(original);
                if(decoded.image.isNull())std::cerr<<name.toStdString()<<": "<<decoded.error.toStdString()<<'\n';
                check(!decoded.image.isNull(),"real recorded camera JPEG compatibility");
                if(decoded.image.size()==QSize(2560,720)||decoded.image.size()==QSize(3840,1080)) {
                    metadata.localIndex=++stereoIndex;
                    stereo.submit(original,metadata,"MJPG",decoded.image.width(),decoded.image.height());
                    check(visible(stereoIndex),"archived stereo passes the stripe check");
                }
            }
            QFile file(dir.filePath("partial_entropy.jpg"));
            check(file.open(QIODevice::WriteOnly)&&file.write(partial)==partial.size(),"save reproducible bad fixture");
        }
        for(int i=2;i<argc;++i) {
            QFile screenshotSample(QString::fromLocal8Bit(argv[i]));
            check(screenshotSample.open(QIODevice::ReadOnly),"open screenshot-derived replay");
            const auto sample=screenshotSample.readAll();
            const auto decoded=decodeJpegStrict(sample);
            check(!decoded.image.isNull(),"screenshot-derived JPEG decodes without warnings");
            stereo.clear();
            metadata.localIndex=1000+i;
            stereo.submit(sample,metadata,"MJPG",decoded.image.width(),decoded.image.height());
            check(rejectedHalf(2),"screenshot-derived stereo pair rejects the actual source half");
            check(stereo.lastStripeEvidence().jpeg==sample&&stereo.lastStripeEvidence().size==decoded.image.size(),
                  "diagnostic export keeps unchanged original bytes and dimensions");
            std::cout<<"PASS: screenshot-derived stripe replay\n";
        }
        std::cout<<"PASS: strict decode, stripe rejection and recovery, and 40 reopened sessions\n";
    } catch(const std::exception &e) {std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
}
