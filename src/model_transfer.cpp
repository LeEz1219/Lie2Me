#include "model_transfer.hpp"
#ifdef LIE2ME_QT
#include <QFile>
#include <QProcess>
#ifdef _WIN32
#include <windows.h>
#endif
#else
#include <gio/gio.h>
#endif

namespace sl::model_transfer {
namespace {
constexpr auto canceled = "Download canceled.";

// Worth another try from where the transfer stopped. Everything else, such as
// a missing file or a full disk, would only fail again.
struct Interrupted : runtime_error {
    using runtime_error::runtime_error;
};
bool transient(int curl) {
    switch (curl) {
    case 5: case 6: case 7: // Name lookup or connection failed.
    case 16: case 92:       // HTTP/2 stream closed.
    case 18:                // Partial file.
    case 28:                // Stalled or timed out.
    case 35:                // TLS connection failed.
    case 52: case 55: case 56: // The connection dropped.
        return true;
    default:
        return false;
    }
}

// One curl process. Appends to a file that already holds received bytes.
void attempt(const string &url, const fs::path &destination, uint64_t maxBytes, std::stop_token stop,
              const std::function<void(uint64_t)> &progress, uint64_t start, uint64_t &received) {
    constexpr auto network = "Download failed. Check your connection and try again.";
    constexpr auto storage = "Could not save the download. Check your free space and try again.";
    constexpr auto oversized = "The download is larger than expected. Please try again later.";
    constexpr auto missing = "Could not start the downloader. Please reinstall Lie2Me.";
    if (stop.stop_requested())
        throw runtime_error(canceled);
    if (!url.starts_with("https://") || url.find('\0') != string::npos || !maxBytes || start > UINT64_MAX - maxBytes)
        throw runtime_error("Invalid download request.");

    // Never load curlrc or let curl open the destination. Give the large
    // training checkpoint extra time without relaxing the stall limit.
    const char *timeout = maxBytes <= 512 * 1024 ? "25" : maxBytes >= (1ULL << 30) ? "14400" : "1800";
    // Resuming a whole file makes curl reject a server that ignores the offset.
    // A slice always names its range. The caller's checksum covers both.
    const string range = start      ? "--range=" + std::to_string(start + received) + "-" +
                                          std::to_string(start + maxBytes - 1)
                         : received ? "--continue-at=" + std::to_string(received)
                                    : "--no-buffer";
    const vector<string> args{
        "-q", range, "--silent", "--fail", "--globoff", "--disallow-username-in-url",
        "--proto", "=https", "--proto-redir", "=https", "--tlsv1.2", "--location", "--max-redirs", "5",
        "--connect-timeout", "15", "--max-time", timeout, "--speed-limit", "1", "--speed-time", "30",
        "--max-filesize", std::to_string(maxBytes - received), "--", url};

    // Apply the same bound even when a server ignores the requested range
    // or sends chunked content without a Content-Length.
    auto copy = [&](auto receive, auto write) {
        char buffer[65536];
        for (;;) {
            if (stop.stop_requested())
                throw runtime_error(canceled);
            const auto bytes = receive(buffer, sizeof buffer);
            if (bytes < 0)
                throw Interrupted(network);
            if (!bytes)
                return;
            if (uint64_t(bytes) > maxBytes - received)
                throw runtime_error(oversized);
            if (!write(buffer, bytes))
                throw runtime_error(storage);
            received += bytes;
            if (progress)
                progress(received);
        }
    };
    auto checkExit = [&](int code) {
        if (code == 63) // CURLE_FILESIZE_EXCEEDED
            throw runtime_error(oversized);
        if (transient(code))
            throw Interrupted(network);
        if (code)
            throw runtime_error(network);
    };

#ifdef LIE2ME_QT
#ifdef _WIN32
    wchar_t directory[MAX_PATH + 1];
    const auto length = GetSystemDirectoryW(directory, MAX_PATH + 1);
    if (!length || length > MAX_PATH)
        throw runtime_error(missing);
    const auto curl = QString::fromWCharArray(directory, length) + "\\curl.exe";
#else
    const auto curl = QStringLiteral("/usr/bin/curl");
#endif
    QStringList arguments;
    for (const auto &arg : args)
        arguments.append(QString::fromStdString(arg));
    QProcess child;
    child.setStandardErrorFile(QProcess::nullDevice());
    child.setStandardInputFile(QProcess::nullDevice());
    QFile output(destination);
    if (!(received ? output.open(QIODevice::WriteOnly | QIODevice::Append)
                   : output.open(QIODevice::WriteOnly | QIODevice::NewOnly, QFile::ReadOwner | QFile::WriteOwner)))
        throw runtime_error(storage);
    try {
        child.start(curl, arguments, QIODevice::ReadOnly);
        if (!child.waitForStarted())
            throw runtime_error(missing);
        // All process access stays on the model worker. Check for cancellation
        // while waiting for input, and drain buffered bytes after process exit.
        copy([&](char *data, qint64 size) -> qint64 {
            while (!child.bytesAvailable() && child.state() != QProcess::NotRunning) {
                if (stop.stop_requested())
                    throw runtime_error(canceled);
                if (!child.waitForReadyRead(100) && child.error() == QProcess::ReadError)
                    throw Interrupted(network);
            }
            return child.bytesAvailable() ? child.read(data, size) : 0;
        }, [&](const char *data, qint64 size) { return output.write(data, size) == size; });
        checkExit(child.exitStatus() == QProcess::NormalExit ? child.exitCode() : -1);
        if (!output.flush())
            throw runtime_error(storage);
        output.close();
        if (output.error() != QFileDevice::NoError)
            throw runtime_error(storage);
        if (stop.stop_requested())
            throw runtime_error(canceled);
    } catch (...) {
        if (child.state() != QProcess::NotRunning) {
            child.kill();
            child.waitForFinished();
        }
        output.close();
        if (stop.stop_requested())
            throw runtime_error(canceled);
        throw;
    }
#else
    vector<const char *> argv{"/usr/bin/curl"};
    for (const auto &arg : args)
        argv.push_back(arg.c_str());
    argv.push_back(nullptr);
    g_autoptr(GFile) file = g_file_new_for_path(destination.c_str());
    g_autoptr(GFileOutputStream) output = received ? g_file_append_to(file, G_FILE_CREATE_PRIVATE, nullptr, nullptr)
                                                   : g_file_create(file, G_FILE_CREATE_PRIVATE, nullptr, nullptr);
    if (!output)
        throw runtime_error(storage);
    g_autoptr(GSubprocess) child = nullptr;
    try {
        child = g_subprocess_newv(argv.data(),
            GSubprocessFlags(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE), nullptr);
        if (!child)
            throw runtime_error(missing);
        g_autoptr(GCancellable) cancel = g_cancellable_new();
        std::stop_callback onStop(stop, [cancel] { g_cancellable_cancel(cancel); });
        auto input = g_subprocess_get_stdout_pipe(child);
        copy([&](char *data, gsize size) {
            return g_input_stream_read(input, data, size, cancel, nullptr);
        }, [&](const char *data, gsize size) {
            return g_output_stream_write_all(G_OUTPUT_STREAM(output), data, size, nullptr, cancel, nullptr);
        });
        if (!g_subprocess_wait(child, cancel, nullptr))
            throw Interrupted(network);
        checkExit(g_subprocess_get_if_exited(child) ? g_subprocess_get_exit_status(child) : -1);
        if (!g_output_stream_close(G_OUTPUT_STREAM(output), cancel, nullptr))
            throw runtime_error(storage);
        if (stop.stop_requested())
            throw runtime_error(canceled);
    } catch (...) {
        if (child) {
            g_subprocess_force_exit(child);
            g_subprocess_wait(child, nullptr, nullptr);
        }
        g_output_stream_close(G_OUTPUT_STREAM(output), nullptr, nullptr);
        if (stop.stop_requested())
            throw runtime_error(canceled);
        throw;
    }
#endif
}
} // namespace

void download(const string &url, const fs::path &destination, uint64_t maxBytes, std::stop_token stop,
              const std::function<void(uint64_t)> &progress, uint64_t start) {
    // The transfer owns the file only once it has created it.
    const bool existed = fs::exists(fs::symlink_status(destination));
    uint64_t received = 0;
    // Metadata requests answer at once or not at all. Large files get several
    // tries, and any progress earns a fresh set.
    const int tries = maxBytes > 512 * 1024 ? 5 : 1;
    try {
        for (int failures = 0;;) {
            const auto before = received;
            try {
                return attempt(url, destination, maxBytes, stop, progress, start, received);
            } catch (const Interrupted &) {
                failures = received > before ? 1 : failures + 1;
                if (failures >= tries || received >= maxBytes)
                    throw;
            }
            if (!received && !existed) { // The next try creates the file again.
                std::error_code ec;
                fs::remove(destination, ec);
            }
            for (double until = now() + (1 << (failures - 1)); now() < until;) {
                if (stop.stop_requested())
                    throw runtime_error(canceled);
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }
    } catch (...) {
        std::error_code ec;
        if (!existed)
            fs::remove(destination, ec);
        throw;
    }
}
} // namespace sl::model_transfer
