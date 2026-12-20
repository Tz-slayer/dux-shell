#pragma once

#include <string>

class QObject;

namespace dms::clipboard {

// Takes ownership of fd and keeps a snapshot until the transfer finishes.
void sendClipboardData(int fd, std::string data, QObject* owner);

}  // namespace dms::clipboard
