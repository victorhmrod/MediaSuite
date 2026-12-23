#include "SizeTarget.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace magnify::engines::ffmpeg {

namespace {
constexpr int kMinimumVideoKbps = 50; // below this H.264 is unwatchable even at 240p
// Measured with VMAF on gameplay: around this density a larger picture stops looking better.
constexpr double kEnoughBitsPerPixel = 0.025;
constexpr std::array kShortSides{1440, 1080, 720, 540, 480, 360, 240};

// What the MP4 index adds: roughly 16 bytes per video frame and 8 per audio frame.
double containerKbps(double fps, bool audio) {
    return (16.0 * fps + (audio ? 8.0 * 47.0 : 0.0)) * 8.0 / 1000.0;
}

int audioKbpsFor(double totalKbps) {
    if (totalKbps < 150) return 32;
    if (totalKbps < 300) return 48;
    if (totalKbps < 800) return 64;
    if (totalKbps < 2000) return 96;
    return 128;
}

QString durationLabel(double seconds) {
    const int total = std::max(0, static_cast<int>(seconds));
    return total >= 3600 ? QStringLiteral("%1 h %2 min").arg(total / 3600).arg(total / 60 % 60)
         : total >= 60   ? QStringLiteral("%1 min").arg(total / 60)
                         : QStringLiteral("%1 s").arg(total);
}
} // namespace

QString SizePlan::quality() const {
    // VMAF on the same clip: about 90 at 0.0145 and 67 at 0.0043.
    if (fidelity >= 0.012) return QStringLiteral("good");
    return fidelity >= 0.006 ? QStringLiteral("fair") : QStringLiteral("low");
}

bool isSizeTargetJob(const magnify::core::JobParameters &params) {
    return params.contains(QStringLiteral("targetSizeBytes"));
}

QString sizeLabel(qint64 bytes) {
    return QStringLiteral("%1 MB").arg(QString::number(bytes / 1'000'000.0, 'g', 6));
}

SizePlan planForSize(const MediaProbeResult &source, const magnify::core::JobParameters &params) {
    SizePlan plan;
    const qint64 target = params.value(QStringLiteral("targetSizeBytes")).toLongLong();
    if (!source.valid || source.width <= 0 || source.height <= 0) {
        plan.error = source.errorMessage.isEmpty() ? QStringLiteral("There is no video in this file.") : source.errorMessage;
        return plan;
    }
    plan.startSeconds = std::max(0.0, params.value(QStringLiteral("trimStart"), 0.0).toDouble());
    double end = source.durationSeconds;
    if (params.contains(QStringLiteral("trimEnd"))) end = std::min(end, params.value(QStringLiteral("trimEnd")).toDouble());
    plan.durationSeconds = end - plan.startSeconds;
    if (target <= 0 || plan.durationSeconds <= 0.0) {
        plan.error = QStringLiteral("The length of this video is unknown, so its size cannot be planned.");
        return plan;
    }

    // Some containers report a timebase instead of a frame rate (90000, 1000).
    double fps = source.frameRate > 0.0 && source.frameRate <= 240.0 ? source.frameRate : 30.0;
    const bool audio = !source.audioCodec.isEmpty() && !params.value(QStringLiteral("removeAudio"), false).toBool();
    const double totalKbps = target * 8.0 / 1000.0 / plan.durationSeconds * 0.98;
    if (audio) {
        plan.audioKbps = audioKbpsFor(totalKbps);
        plan.audioChannels = plan.audioKbps < 64 || source.audioChannels == 1 ? 1 : 2;
    }
    const auto videoBudget = [&](double rate) { return totalKbps - plan.audioKbps - containerKbps(rate, audio); };
    if (videoBudget(std::min(fps, 30.0)) < kMinimumVideoKbps) {
        const double smallestKbps = kMinimumVideoKbps + (audio ? 32 : 0) + containerKbps(std::min(fps, 30.0), audio);
        plan.error = QStringLiteral("Too long for %1. At most about %2 fits; trim it or pick a larger size.")
                         .arg(sizeLabel(target), durationLabel(target * 8.0 / 1000.0 * 0.98 / smallestKbps));
        return plan;
    }

    // Spending more than the source did only makes a bigger file, not a better one.
    const double sourceKbps = source.bitrateBps > 0 ? source.bitrateBps / 1000.0 * 1.5 : 1e9;
    const int sourceShort = std::min(source.width, source.height);
    const double aspect = double(std::max(source.width, source.height)) / sourceShort;
    const auto density = [&](int side, double rate) {
        return std::min(videoBudget(rate), sourceKbps) * 1000.0 / (side * side * aspect * rate);
    };
    // Too few bits per pixel turn into blocks. First give up frames above 30 per second, then resolution.
    if (fps > 31.0 && density(sourceShort, fps) < kEnoughBitsPerPixel) {
        fps = 30.0;
        plan.frameRate = 30;
    }
    plan.shortSide = sourceShort;
    while (density(plan.shortSide, fps) < kEnoughBitsPerPixel && useSmallerResolution(plan)) {}
    plan.videoKbps = static_cast<int>(std::min(videoBudget(fps), sourceKbps));
    plan.fidelity = density(std::min(sourceShort, 1080), 30.0);
    return plan;
}

bool useSmallerResolution(SizePlan &plan) {
    const auto side = std::find_if(kShortSides.begin(), kShortSides.end(), [&plan](int value) { return value < plan.shortSide; });
    if (side == kShortSides.end()) return false;
    plan.shortSide = *side;
    plan.resize = true;
    return true;
}

QStringList buildSizeTargetArgs(const magnify::core::ConversionJob &job, const SizePlan &plan, int pass,
                                 const QString &passLog) {
    QStringList args{QStringLiteral("-y"), QStringLiteral("-hide_banner"), QStringLiteral("-loglevel"), QStringLiteral("error")};
    if (plan.startSeconds > 0.0) args << QStringLiteral("-ss") << QString::number(plan.startSeconds, 'f', 3);
    args << QStringLiteral("-i") << job.inputPath();
    args << QStringLiteral("-t") << QString::number(plan.durationSeconds, 'f', 3);
    // Capital V skips cover art, which is stored as a video stream.
    args << QStringLiteral("-map") << QStringLiteral("0:V:0");

    // Judged on the decoded frame, after phone rotation, so portrait videos shrink by their width.
    // H.264 in 4:2:0 also needs even sides.
    QStringList filters;
    if (plan.frameRate > 0) filters << QStringLiteral("fps=%1").arg(plan.frameRate);
    filters << (plan.resize
                    ? QStringLiteral("scale=w='if(gt(iw,ih),-2,%1)':h='if(gt(iw,ih),%1,-2)':flags=lanczos").arg(plan.shortSide)
                    : QStringLiteral("scale=w='trunc(iw/2)*2':h='trunc(ih/2)*2'"));
    args << QStringLiteral("-vf") << filters.join(',');

    // Always libx264: GPU encoders have no two-pass statistics and miss the target.
    // The same frames must reach both passes, whatever the output format.
    args << QStringLiteral("-fps_mode") << QStringLiteral("vfr")
         << QStringLiteral("-c:v") << QStringLiteral("libx264") << QStringLiteral("-preset") << QStringLiteral("medium")
         << QStringLiteral("-pix_fmt") << QStringLiteral("yuv420p")
         << QStringLiteral("-b:v") << QStringLiteral("%1k").arg(plan.videoKbps)
         << QStringLiteral("-pass") << QString::number(pass) << QStringLiteral("-passlogfile") << passLog;
    args << QStringLiteral("-progress") << QStringLiteral("pipe:1") << QStringLiteral("-nostats");
    if (pass == 1) {
        args << QStringLiteral("-an") << QStringLiteral("-f") << QStringLiteral("null") << QStringLiteral("-");
        return args;
    }
    if (plan.audioKbps > 0) {
        args << QStringLiteral("-map") << QStringLiteral("0:a:0") << QStringLiteral("-c:a") << QStringLiteral("aac")
             << QStringLiteral("-b:a") << QStringLiteral("%1k").arg(plan.audioKbps)
             << QStringLiteral("-ac") << QString::number(plan.audioChannels);
    }
    // The index goes first so chats and browsers can start playing at once.
    args << QStringLiteral("-movflags") << QStringLiteral("+faststart") << QStringLiteral("-f") << QStringLiteral("mp4")
         << job.outputPath();
    return args;
}

} // namespace magnify::engines::ffmpeg
