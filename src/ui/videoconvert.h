#pragma once

// Fast software YUV -> ARGB conversion for frames delivered to a
// QVideoSink. Qt's QVideoFrame::toImage() re-converts every 1080p frame in
// scalar code (~50 ms on a modest desktop), which alone caps playback
// below 24 fps. libyuv does the same job with SIMD in a few ms. Builds
// without libyuv keep the toImage() fallback.
#include <QImage>
#include <QVideoFrame>
#include <QVideoFrameFormat>

#ifdef BOX_HAVE_LIBYUV
#include <libyuv.h>
#endif

namespace VideoConvert {
// Returns true when `out` holds the frame (owned, ARGB32_Premultiplied).
// Unsupported formats/handles return false so the caller can fall back.
inline bool toArgbImage(QVideoFrame frame, QImage *out) {
#ifdef BOX_HAVE_LIBYUV
    if (!out || !frame.isValid())
        return false;
    const QSize size = frame.size();
    const int w = size.width();
    const int h = size.height();
    if (w <= 0 || h <= 0 || (w & 1) || (h & 1))
        return false; // libyuv needs even dimensions
    const QVideoFrameFormat::PixelFormat pf =
        frame.surfaceFormat().pixelFormat();
    switch (pf) {
    case QVideoFrameFormat::Format_YUV420P:
    case QVideoFrameFormat::Format_YV12:
    case QVideoFrameFormat::Format_NV12:
    case QVideoFrameFormat::Format_NV21:
    case QVideoFrameFormat::Format_YUYV:
    case QVideoFrameFormat::Format_UYVY:
        break;
    default:
        return false;
    }
    if (!frame.map(QVideoFrame::ReadOnly))
        return false;
    const uchar *p0 = frame.bits(0);
    const uchar *p1 = frame.bits(1);
    const uchar *p2 = frame.bits(2);
    const int s0 = int(frame.bytesPerLine(0));
    const int s1 = int(frame.bytesPerLine(1));
    const int s2 = int(frame.bytesPerLine(2));
    QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
    int rc = -1;
    if (!img.isNull()) {
        uint8_t *dst = img.bits();
        const int dstStride = int(img.bytesPerLine());
        switch (pf) {
        case QVideoFrameFormat::Format_YUV420P:
            if (p0 && p1 && p2 && s0 > 0 && s1 > 0 && s2 > 0)
                rc = libyuv::I420ToARGB(p0, s0, p1, s1, p2, s2, dst,
                                        dstStride, w, h);
            break;
        case QVideoFrameFormat::Format_YV12:
            // Qt's YV12 stores V in plane 1 and U in plane 2.
            if (p0 && p1 && p2 && s0 > 0 && s1 > 0 && s2 > 0)
                rc = libyuv::I420ToARGB(p0, s0, p2, s2, p1, s1, dst,
                                        dstStride, w, h);
            break;
        case QVideoFrameFormat::Format_NV12:
            if (p0 && p1 && s0 > 0 && s1 > 0)
                rc = libyuv::NV12ToARGB(p0, s0, p1, s1, dst, dstStride, w, h);
            break;
        case QVideoFrameFormat::Format_NV21:
            if (p0 && p1 && s0 > 0 && s1 > 0)
                rc = libyuv::NV21ToARGB(p0, s0, p1, s1, dst, dstStride, w, h);
            break;
        case QVideoFrameFormat::Format_YUYV:
            if (p0 && s0 > 0)
                rc = libyuv::YUY2ToARGB(p0, s0, dst, dstStride, w, h);
            break;
        case QVideoFrameFormat::Format_UYVY:
            if (p0 && s0 > 0)
                rc = libyuv::UYVYToARGB(p0, s0, dst, dstStride, w, h);
            break;
        default:
            break;
        }
    }
    frame.unmap();
    if (rc != 0)
        return false;
    *out = img;
    return true;
#else
    Q_UNUSED(frame);
    Q_UNUSED(out);
    return false;
#endif
}
} // namespace VideoConvert
