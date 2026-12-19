#pragma once
#include <QCoreApplication>
#include <QStandardPaths>

namespace sl {
// Enumeration and capture must use the same FFmpeg build. A macOS app opened
// from Finder does not normally inherit the user's Homebrew PATH.
inline QString ffmpegPath() {
    QStringList dirs;
    if (QCoreApplication::instance())
        dirs << QCoreApplication::applicationDirPath();
#ifdef Q_OS_MACOS
    dirs << QStringLiteral("/opt/homebrew/bin");
#endif
    const auto local = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"), dirs);
    return local.isEmpty() ? QStandardPaths::findExecutable(QStringLiteral("ffmpeg")) : local;
}
} // namespace sl
