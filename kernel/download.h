// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <string_view>

namespace idroid::download {

// On 24B156 the Downloads service can start and even finish importing a
// Safari download before WebKit's last write. A clone (even a real reflink)
// cannot see subsequent writes. Coordinate just this handoff, leaving ordinary
// clonefile calls free to snapshot a file with open writers.

// macOS stages a download in a folder of its own, `<name>.download`, holding the
// file `<name>`, and its mover renames that file into the folder the user chose.
// The folder may be anywhere - a download to the Desktop stages there too - so
// its name says it is staging, not its place. The file inside keeps the name the
// download had before the name collided, so the two need not match.
inline bool bundle(std::string_view path) {
  size_t last = path.find_last_of('/');
  if (last == path.npos || last + 1 == path.size() || last == 0) return false;
  size_t before = path.rfind('/', last - 1);  // the '/' that opens the folder itself
  std::string_view folder = path.substr(before + 1, last - before - 1);
  return folder.size() > 9 && folder.ends_with(".download");
}

inline bool staging(std::string_view path) {
  return path.find("/Library/Safari/Downloads/") != path.npos || bundle(path);
}

inline bool writer(const char* exe, const char* path, int flags) {
  return (flags & (O_ACCMODE | O_CREAT | O_EXCL)) == (O_WRONLY | O_CREAT | O_EXCL) &&
         std::string_view(exe).ends_with("/com.apple.WebKit.Networking") && staging(path);
}

// Who publishes a finished download: the Downloads service on iOS, and on macOS
// Safari's broker, or Safari itself where the download belongs to the app.
inline bool mover(const char* exe) {
  std::string_view e(exe);
  return e.ends_with("/com.apple.DocumentManagerCore.Downloads") ||
         e.ends_with("/com.apple.Safari.SandboxBroker") ||
         e.ends_with("/com.apple.Safari") || e.ends_with("/MacOS/Safari");
}

// Whether exe publishes a staged download at path, by cloning it or by renaming
// it out of its bundle. Either way the producer may still be writing.
inline bool importing(const char* exe, const char* path) {
  return mover(exe) && staging(path);
}

// Called only for a successful O_CREAT | O_EXCL. On failure allow WebKit
// to retry the same name, unless it already names a different file.
inline int lock_writer(int fd, const char* path) {
  if (flock(fd, LOCK_EX | LOCK_NB) == 0) return 0;
  int error = errno;
  struct stat opened, named;
  if (fstat(fd, &opened) == 0 && lstat(path, &named) == 0 &&
      opened.st_dev == named.st_dev && opened.st_ino == named.st_ino)
    unlink(path);
  return error;
}

// The writer holds LOCK_EX until the last close of its open file description,
// including on process exit. Bound the wait for a stalled producer: a timeout
// must not publish a prefix.
inline int settled(int fd) {
  for (int tries = 0; flock(fd, LOCK_SH | LOCK_NB) != 0; ++tries) {
    if (errno != EWOULDBLOCK) return errno;
    if (tries == 200) return ETIMEDOUT;
    usleep(5000);
  }
  return 0;
}

// Check on the opened inode and refresh even when the lock is immediately
// available: the old lstat could predate that close.
inline int snapshot(int fd, struct stat& st) {
  int error = settled(fd);
  return error ? error : (fstat(fd, &st) == 0 ? 0 : errno);
}

}  // namespace idroid::download
