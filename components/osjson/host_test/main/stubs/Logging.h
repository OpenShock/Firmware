#pragma once

// host_support's Logging.h, except that the OS_LOG* macros hand the formatted line to the test: what the firmware would
// print on the console and pass to the log tap.
#include_next <Logging.h>

#include <cstdio>
#include <string>

namespace LogCapture {
  inline std::string text;

  template<typename... Args>
  void Write(const char* format, Args... args)
  {
    char line[4096];
    std::snprintf(line, sizeof(line), format, args...);
    text += line;
    text += '\n';
  }
}  // namespace LogCapture

#undef OS_LOGV
#undef OS_LOGD
#undef OS_LOGI
#undef OS_LOGW
#undef OS_LOGE
#undef OS_LOGN
#define OS_LOGV(TAG, format, ...) LogCapture::Write(format, ##__VA_ARGS__)
#define OS_LOGD(TAG, format, ...) LogCapture::Write(format, ##__VA_ARGS__)
#define OS_LOGI(TAG, format, ...) LogCapture::Write(format, ##__VA_ARGS__)
#define OS_LOGW(TAG, format, ...) LogCapture::Write(format, ##__VA_ARGS__)
#define OS_LOGE(TAG, format, ...) LogCapture::Write(format, ##__VA_ARGS__)
#define OS_LOGN(TAG, format, ...) LogCapture::Write(format, ##__VA_ARGS__)
