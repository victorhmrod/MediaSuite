#pragma once

#include <QString>
#include <QStringList>

#include "core/ConversionJob.h"
#include "engines/IMediaEngine.h"

namespace magnify::engines::ffmpeg {

// "Compress to size": job parameters
//   targetSizeBytes  the result must not be larger than this
//   removeAudio      drop the sound and give its share to the picture
//   trimStart/trimEnd (seconds, optional)
// H.264/AAC in MP4, encoded in two passes so the bitrate lands on the target.
struct SizePlan {
    QString error; // set when the video cannot fit; the other fields are then unusable
    double startSeconds = 0.0;
    double durationSeconds = 0.0;
    int videoKbps = 0;
    int audioKbps = 0; // 0 = no audio
    int audioChannels = 2;
    int shortSide = 0; // height of a landscape video, width of a portrait one
    bool resize = false;
    int frameRate = 0; // 0 = keep
    double fidelity = 0.0; // bits per pixel of the original picture at 30 fps

    QString quality() const; // compared with the original: "good", "fair" or "low"
};

bool isSizeTargetJob(const magnify::core::JobParameters &params);

// "8 MB". Megabytes are 1,000,000 bytes, so a result also fits where a site counts 1,048,576.
QString sizeLabel(qint64 bytes);

SizePlan planForSize(const MediaProbeResult &source, const magnify::core::JobParameters &params);

// Moves the plan one resolution down; false when it is already the smallest.
bool useSmallerResolution(SizePlan &plan);

// pass 1 only measures the video and writes statistics; pass 2 writes the file.
QStringList buildSizeTargetArgs(const magnify::core::ConversionJob &job, const SizePlan &plan, int pass,
                                 const QString &passLog);

} // namespace magnify::engines::ffmpeg
