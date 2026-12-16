// SPDX-License-Identifier: GPL-3.0-or-later

// Host tests of the macOS Safari download handoff (kernel/download.h).
// macOS stages a download in a folder of its own, `<name>.download`, inside
// whichever folder the user chose, and its mover renames the file out of that
// bundle. WebKit may still be writing when the mover acts, so the producer and
// consumer handoff iOS takes for its Downloads service has to hold here too, or
// Safari publishes a prefix. The coordination reads the path and the process,
// not the profile, so these checks hold on iOS and macOS alike.
//   scripts/test-host.sh
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../../kernel/download.h"

using namespace idroid::download;

static int failures;

static void check(bool ok, const char* what) {
  if (!ok) {
    fprintf(stderr, "FAIL %s\n", what);
    ++failures;
  } else {
    printf("ok %s\n", what);
  }
}

// The processes a download names, as the guest reports them.
static const char* kWeb = "/com.apple.WebKit.Networking";
static const char* kBroker =
    "/Applications/Safari.app/Contents/XPCServices/com.apple.Safari.SandboxBroker.xpc/"
    "Contents/MacOS/com.apple.Safari.SandboxBroker";
static const char* kSafari = "/Applications/Safari.app/Contents/MacOS/Safari";
static const char* kService =
    "/System/Library/PrivateFrameworks/DocumentManagerCore.framework/Versions/A/XPCServices/"
    "com.apple.DocumentManagerCore.Downloads.xpc/Contents/MacOS/com.apple.DocumentManagerCore.Downloads";

static void shapes() {
  check(staging("/Users/darwin/Downloads/steam.dmg.download/steam.dmg") &&
            staging("/Users/darwin/Desktop/untitled folder/test.zip.download/test.zip"),
        "a macOS bundle stages in any folder the user chose");
  check(!staging("/Users/darwin/Downloads/steam.dmg.download") &&
            !staging("/Users/darwin/Downloads/steam.dmg") &&
            !staging("/Users/darwin/Desktop/notes.txt"),
        "the bundle folder, the published file and plain files are not staging");
  check(staging("/Library/Safari/Downloads/id/file"), "iOS staging still stages");
  check(!staging("/Library/Safari/Downloads") && !bundle("/Library/Safari/Downloads"),
        "the iOS Downloads folder itself is not a bundle");
  check(bundle("/a.download/b") && !bundle("/a.download") && !bundle("b"),
        "only a folder named *.download holds a staged file");
}

static void movers() {
  const char* staged = "/Users/darwin/Downloads/test.dmg.download/test.dmg";
  const int flags = O_WRONLY | O_CREAT | O_EXCL;
  check(writer(kWeb, staged, flags), "WebKit writes into the bundle");
  check(!writer(kWeb, staged, O_WRONLY) && !writer(kBroker, staged, flags),
        "only an exclusive creation by WebKit is the writer");
  check(!writer(kWeb, "/Users/darwin/Desktop/notes.txt", flags),
        "an ordinary file stays independent");
  check(importing(kBroker, staged) && importing(kSafari, staged) && importing(kService, staged),
        "every macOS mover publishes a staged file");
  check(!importing(kWeb, staged) && !importing(kBroker, "/Users/darwin/Desktop/notes.txt"),
        "the writer and ordinary files are not movers");
}

// The whole download: WebKit writes into the bundle, the mover waits for the
// last write, and only the complete file is published.
static void handoff(const char* root) {
  char folder[600], bundle[600], staged[600], published[600];
  snprintf(folder, sizeof folder, "%s/Downloads", root);
  if (mkdir(folder, 0700)) {
    perror("mkdir");
    exit(1);
  }
  snprintf(bundle, sizeof bundle, "%s/test.dmg.download", folder);
  if (mkdir(bundle, 0700)) {
    perror("mkdir");
    exit(1);
  }
  snprintf(staged, sizeof staged, "%s/test.dmg", bundle);
  snprintf(published, sizeof published, "%s/test.dmg", folder);

  const int flags = O_WRONLY | O_CREAT | O_EXCL;
  int out = open(staged, flags, 0600);
  check(out >= 0 && writer(kWeb, staged, flags) && lock_writer(out, staged) == 0,
        "WebKit opens the staged file and holds it");
  int in = open(staged, O_RDONLY);
  check(in >= 0 && write(out, "head", 4) == 4, "the first block lands");
  check(settled(in) == ETIMEDOUT, "the mover waits while WebKit is still writing");
  check(write(out, "tail", 4) == 4, "the last block lands");
  close(out);
  check(settled(in) == 0, "the mover sees the closed writer");
  struct stat st{};
  check(snapshot(in, st) == 0 && st.st_size == 8, "the snapshot holds every block");
  close(in);
  check(rename(staged, published) == 0, "the mover publishes the file");
  struct stat done{};
  check(stat(published, &done) == 0 && done.st_size == 8 && access(staged, F_OK) != 0,
        "the published file is complete and the bundle is empty");
  check(rmdir(bundle) == 0, "the bundle folder goes away");
}

// Two writers at one staged name: the loser's cleanup must not remove a file
// already placed under a new inode.
static void contention(const char* root) {
  char folder[600], bundle[600], staged[600];
  snprintf(folder, sizeof folder, "%s/Desktop", root);
  if (mkdir(folder, 0700)) {
    perror("mkdir");
    exit(1);
  }
  snprintf(bundle, sizeof bundle, "%s/test.zip.download", folder);
  if (mkdir(bundle, 0700)) {
    perror("mkdir");
    exit(1);
  }
  snprintf(staged, sizeof staged, "%s/test.zip", bundle);

  const int flags = O_WRONLY | O_CREAT | O_EXCL;
  int out = open(staged, flags, 0600);
  int shared = open(staged, O_RDONLY);
  check(out >= 0 && shared >= 0 && flock(shared, LOCK_SH | LOCK_NB) == 0,
        "a reader holds the bundle");
  check(lock_writer(out, staged) == EWOULDBLOCK, "the writer reports contention");
  int retry = open(staged, flags, 0600);
  check(retry >= 0, "exclusive creation can retry after a failed lock");
  check(lock_writer(out, staged) == EWOULDBLOCK && access(staged, F_OK) == 0,
        "a replacement at the staged name survives cleanup");
  close(shared);
  close(out);
  close(retry);
  unlink(staged);
  rmdir(bundle);
}

int main() {
  const char* tmp = getenv("TMPDIR");
  if (!tmp || !*tmp) tmp = access("/data/local/tmp", W_OK) == 0 ? "/data/local/tmp" : "/tmp";
  char root[512];
  snprintf(root, sizeof root, "%s/macosdownloadtest.XXXXXX", tmp);
  if (!mkdtemp(root)) {
    perror("mkdtemp");
    return 1;
  }
  shapes();
  movers();
  handoff(root);
  contention(root);
  rmdir(root);
  if (failures) {
    fprintf(stderr, "macosdownloadtest: %d failed\n", failures);
    return 1;
  }
  printf("macosdownloadtest: all ok\n");
  return 0;
}