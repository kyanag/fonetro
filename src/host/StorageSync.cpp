#include "StorageSync.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace fonetro {

namespace {

bool sync_file(const std::filesystem::path &path)
{
#ifdef _WIN32
   const int fd = ::_wopen(path.c_str(), _O_RDWR | _O_BINARY);
   if (fd < 0) {
      return false;
   }
   const bool ok = ::_commit(fd) == 0;
   ::_close(fd);
   return ok;
#else
   const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
   if (fd < 0) {
      return false;
   }
   const bool ok = ::fsync(fd) == 0;
   ::close(fd);
   return ok;
#endif
}

bool sync_directory(const std::filesystem::path &dir)
{
#ifdef _WIN32
   // Windows has no directory fsync; file flushes above are the best we can do.
   (void)dir;
   return true;
#else
   const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
   if (fd < 0) {
      return false;
   }
   const bool ok = ::fsync(fd) == 0;
   ::close(fd);
   return ok;
#endif
}

} // namespace

bool sync_directory_durable(const std::filesystem::path &dir)
{
   std::error_code ec;
   if (!std::filesystem::is_directory(dir, ec)) {
      return true; // nothing written by core yet
   }
   bool ok = true;
   std::filesystem::recursive_directory_iterator it(
       dir, std::filesystem::directory_options::skip_permission_denied, ec);
   if (ec) {
      return false;
   }
   const std::filesystem::recursive_directory_iterator end;
   for (; it != end; it.increment(ec)) {
      if (ec) {
         ok = false;
         ec.clear();
         continue;
      }
      std::error_code type_ec;
      if (!it->is_regular_file(type_ec)) {
         continue;
      }
      if (!sync_file(it->path())) {
         ok = false;
      }
   }
   if (!sync_directory(dir)) {
      ok = false;
   }
   return ok;
}

} // namespace fonetro
