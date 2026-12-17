#pragma once
#include <QByteArrayView>
#include <QImage>
#include <QString>

struct JpegDecodeResult {
    QImage image;
    QString error;
};
// Decode every entropy-coded block. A libjpeg recovery warning is a rejected
// sample, even when a tolerant decoder could return a partially filled image.
JpegDecodeResult decodeJpegStrict(QByteArrayView bytes,QSize expectedSize={},bool halfSize=false);
