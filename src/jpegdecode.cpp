#include "jpegdecode.h"
#include <cstddef>
#include <cstdio>
#include <csetjmp>
#include <memory>
#include <limits>
#include <QtJpeg/jpeglib.h>

namespace {
struct ErrorManager {
    jpeg_error_mgr manager{};
    std::jmp_buf jump;
    char message[JMSG_LENGTH_MAX]{};
};
void reject(j_common_ptr info) {
    auto *error=reinterpret_cast<ErrorManager *>(info->err);
    (*info->err->format_message)(info,error->message);
    std::longjmp(error->jump,1);
}
void message(j_common_ptr info,int level) {
    // libjpeg normally conceals missing entropy data and emits only a warning.
    // Reject the sample instead of accepting its grey/striped reconstructed tail.
    if(level<0)reject(info);
}
struct DecodeState {
    jpeg_decompress_struct decoder{};
    ErrorManager error;
    QImage image;
    bool created=false;
    ~DecodeState() {if(created)jpeg_destroy_decompress(&decoder);}
};
}
JpegDecodeResult decodeJpegStrict(QByteArrayView bytes,QSize expectedSize,bool halfSize) {
    if(bytes.isEmpty()||quint64(bytes.size())>std::numeric_limits<unsigned long>::max())
        return {{},QStringLiteral("Invalid JPEG byte count")};
    // All mutable resources live on the heap before setjmp. No C++ object with
    // a destructor is constructed across a libjpeg call that can longjmp.
    const auto state=std::make_unique<DecodeState>();
    state->decoder.err=jpeg_std_error(&state->error.manager);
    state->error.manager.error_exit=reject;state->error.manager.emit_message=message;
    if(setjmp(state->error.jump))return {{},QString::fromLatin1(state->error.message)};
    state->created=true;
    jpeg_create_decompress(&state->decoder);
    jpeg_mem_src(&state->decoder,reinterpret_cast<const unsigned char *>(bytes.data()),static_cast<unsigned long>(bytes.size()));
    if(jpeg_read_header(&state->decoder,TRUE)!=JPEG_HEADER_OK)return {{},QStringLiteral("Missing JPEG image header")};
    if(state->decoder.data_precision!=8||quint64(state->decoder.image_width)*state->decoder.image_height>64ULL*1024*1024)
        return {{},QStringLiteral("Unsupported JPEG precision or dimensions")};
    if(!expectedSize.isEmpty()&&(state->decoder.image_width!=unsigned(expectedSize.width())||state->decoder.image_height!=unsigned(expectedSize.height())))
        return {{},QStringLiteral("JPEG dimensions %1x%2 differ from negotiated %3x%4")
            .arg(state->decoder.image_width).arg(state->decoder.image_height).arg(expectedSize.width()).arg(expectedSize.height())};
    // Still check the native dimensions and decode every entropy block.
    if(halfSize){state->decoder.scale_num=1;state->decoder.scale_denom=2;}
    state->decoder.out_color_space=JCS_EXT_BGRA;
    if(!jpeg_start_decompress(&state->decoder))return {{},QStringLiteral("JPEG decompression did not start")};
    state->image=QImage(int(state->decoder.output_width),int(state->decoder.output_height),QImage::Format_ARGB32);
    if(state->image.isNull())return {{},QStringLiteral("Cannot allocate JPEG output image")};
    while(state->decoder.output_scanline<state->decoder.output_height) {
        JSAMPROW row=state->image.scanLine(int(state->decoder.output_scanline));
        if(jpeg_read_scanlines(&state->decoder,&row,1)!=1)return {{},QStringLiteral("Incomplete JPEG scanline")};
    }
    if(!jpeg_finish_decompress(&state->decoder))return {{},QStringLiteral("Incomplete JPEG scan")};
    return {state->image,{}};
}
