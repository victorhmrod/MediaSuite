#include "DocumentEngine.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include "core/ConversionJob.h"
#include "core/HostProcess.h"

using magnify::core::ConversionJob;
using magnify::core::JobStatus;

namespace magnify::engines::document {

DocumentEngine::DocumentEngine(QObject *parent) : IMediaEngine(parent) {
}

QString DocumentEngine::sofficeExecutable() {
#ifdef Q_OS_ANDROID
    return QStringLiteral("soffice"); // part of the application, see HostProcess
#endif
    // Inside a Flatpak sandbox, PATH/filesystem lookups below only see the
    // sandbox, not the host — LibreOffice living on the host would always
    // look "missing" even when it's genuinely installed. flatpak-spawn
    // --host resolves a bare command against the host's own PATH, so just
    // hand it "soffice" directly and let that (or the errorOccurred handler
    // in startConversion, if it's really not installed) sort it out.
    if (magnify::core::HostProcess::isSandboxed()) {
        return QStringLiteral("soffice");
    }

    const QString onPath = QStandardPaths::findExecutable(QStringLiteral("soffice"));
    if (!onPath.isEmpty()) {
        return onPath;
    }
    // findExecutable() already covers the common case everywhere (soffice
    // on PATH, which is how LibreOffice installs on Linux via a package
    // manager); these are just fallbacks for installers that don't put it
    // on PATH, so only the ones for the current OS are worth checking.
#if defined(Q_OS_WIN)
    const QStringList candidates{
        QStringLiteral("C:/Program Files/LibreOffice/program/soffice.exe"),
        QStringLiteral("C:/Program Files (x86)/LibreOffice/program/soffice.exe"),
    };
#elif defined(Q_OS_MACOS)
    const QStringList candidates{
        QStringLiteral("/Applications/LibreOffice.app/Contents/MacOS/soffice"),
    };
#else
    const QStringList candidates{
        QStringLiteral("/usr/bin/soffice"),
        QStringLiteral("/usr/lib/libreoffice/program/soffice"),
        QStringLiteral("/opt/libreoffice/program/soffice"),
        QStringLiteral("/snap/bin/libreoffice.soffice"),
    };
#endif
    for (const QString &candidate : candidates) {
        if (QFileInfo::exists(candidate)) {
            return candidate;
        }
    }
    return QString();
}

MediaProbeResult DocumentEngine::probe(const QString &filePath) {
    MediaProbeResult result;
    result.valid = QFileInfo(filePath).exists();
    if (!result.valid) {
        result.errorMessage = QStringLiteral("File does not exist: %1").arg(filePath);
    }
    return result;
}

void DocumentEngine::startConversion(ConversionJob *job) {
    job->setStatus(JobStatus::Preparing);

    const QString soffice = sofficeExecutable();
    if (soffice.isEmpty()) {
        finishJob(job, false,
                  QStringLiteral("LibreOffice (soffice) was not found. Install it to convert documents."));
        return;
    }

    const QFileInfo outInfo(job->outputPath());
    QDir().mkpath(outInfo.absolutePath());

    const QFileInfo inInfo(job->inputPath());
    const QString targetExt = job->targetFormat().toLower();
    // LibreOffice needs its own isolated user profile directory per
    // concurrent instance, or parallel jobs corrupt each other's lock files.
    // Give each job a private one under the temp dir.
    const QString workDir =
        QDir(magnify::core::HostProcess::sharedTempDir())
            .filePath(QStringLiteral("magnify_soffice_%1").arg(job->id().toString(QUuid::WithoutBraces)));
    const QString userInstallArg =
        QStringLiteral("-env:UserInstallation=file:///%1/profile").arg(QDir::fromNativeSeparators(workDir));

    // soffice writes "<source-basename>.<targetExt>" into --outdir and accepts
    // no other name. Next to the source, that could be the source itself or
    // another file of the user, so it writes into a folder of its own and the
    // result moves to job->outputPath() afterwards.
    const QString resultDir = workDir + QStringLiteral("/result");
    QDir().mkpath(resultDir);
    const QString producedPath = QDir(resultDir).filePath(inInfo.completeBaseName() + QStringLiteral(".") + targetExt);

    const QStringList args{
        QStringLiteral("--headless"),
        QStringLiteral("--norestore"),
        userInstallArg,
        QStringLiteral("--convert-to"), targetExt,
        QStringLiteral("--outdir"), resultDir,
        job->inputPath(),
    };

    job->setStatus(JobStatus::Running);

    auto *process = new QProcess(this);
    m_runningProcesses.insert(job->id(), process);

    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, job, process, producedPath, workDir](int exitCode, QProcess::ExitStatus exitStatus) {
                m_runningProcesses.remove(job->id());

                bool success =
                    exitStatus == QProcess::NormalExit && exitCode == 0 && QFileInfo::exists(producedPath);
                if (success) {
                    QFile::remove(job->outputPath());
                    success = QFile::rename(producedPath, job->outputPath());
                }

                const QString error =
                    success ? QString()
                            : (QStringLiteral("LibreOffice conversion failed: ") +
                               QString::fromUtf8(process->readAllStandardOutput() + process->readAllStandardError()));
                finishJob(job, success, error);

                QDir(workDir).removeRecursively();
                process->deleteLater();
            });

    connect(process, &QProcess::errorOccurred, this, [this, job, workDir](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) QDir(workDir).removeRecursively();
        if (m_runningProcesses.contains(job->id())) {
            finishJob(job, false, QStringLiteral("Failed to start LibreOffice (soffice)."));
        }
    });

    magnify::core::HostProcess::start(process, soffice, args);
}

void DocumentEngine::finishJob(ConversionJob *job, bool success, const QString &errorMessage) {
    if (success) {
        job->setProgressPercent(100);
        job->setStatus(JobStatus::Completed);
    } else {
        job->setErrorMessage(errorMessage);
        job->setStatus(JobStatus::Failed);
    }
    emit jobFinished(job->id(), success, errorMessage);
}

void DocumentEngine::cancelConversion(const QUuid &jobId) {
    if (auto *process = m_runningProcesses.value(jobId)) {
        process->kill();
    }
}

} // namespace magnify::engines::document
