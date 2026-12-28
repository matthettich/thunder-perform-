// A lock on a file, held for as long as the object lives and dropped by the system when the process ends however it does.
// It tells two instances of the app apart (decision 67).
#ifndef TP_UI_FILE_LOCK_H
#define TP_UI_FILE_LOCK_H

#include <cstdint>
#include <string>

namespace tp {
namespace ui {

class FileLock {
 public:
  FileLock() = default;
  FileLock(const FileLock&) = delete;
  FileLock& operator=(const FileLock&) = delete;
  ~FileLock() { release(); }
  // False only when someone else holds it. Where a file cannot be made or locked at all, there is nothing to tell two
  // apart with, and the answer is true.
  bool take(const std::string& path);
  void release();

 private:
  intptr_t handle_ = -1;
};

}  // namespace ui
}  // namespace tp
#endif
