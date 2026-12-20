#include "clipboard/clipboard_writer.hpp"

#include <QDebug>
#include <QObject>
#include <QSocketNotifier>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace dms::clipboard {
namespace {

class ClipboardWriter final : public QObject {
public:
    ClipboardWriter(int fd, std::string data, QObject* owner)
        : QObject(owner), fd_(fd), data_(std::move(data)), notifier_(fd, QSocketNotifier::Write, this) {
        connect(&notifier_, &QSocketNotifier::activated, this, [this] { writeAvailable(); });
    }

    ~ClipboardWriter() override {
        notifier_.setEnabled(false);
        if (fd_ >= 0) ::close(fd_);
    }

    void writeAvailable() {
        while (offset_ < data_.size()) {
            const ssize_t n = ::write(fd_, data_.data() + offset_, data_.size() - offset_);
            if (n > 0) {
                offset_ += static_cast<size_t>(n);
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
            if (n < 0 && errno != EPIPE) qWarning() << "Clipboard write failed:" << std::strerror(errno);
            break;
        }
        notifier_.setEnabled(false);
        ::close(fd_);
        fd_ = -1;
        deleteLater();
    }

private:
    int fd_;
    const std::string data_;
    size_t offset_ = 0;
    QSocketNotifier notifier_;
};

}  // namespace

void sendClipboardData(int fd, std::string data, QObject* owner) {
    // Self-transfers share the reader's event loop, so a blocking write can deadlock.
    const int flags = ::fcntl(fd, F_GETFL);
    if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        qWarning() << "Cannot prepare clipboard write:" << std::strerror(errno);
        ::close(fd);
        return;
    }
    (new ClipboardWriter(fd, std::move(data), owner))->writeAvailable();
}

}  // namespace dms::clipboard
