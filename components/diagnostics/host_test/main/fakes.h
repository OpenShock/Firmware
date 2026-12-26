#pragma once

#include <esp_err.h>

#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <vector>

// The hardware and network around the upload path.
namespace Fakes {
  struct Request {
    std::string url;
    std::map<std::string, std::string> headers;
    std::string body;  // As far as it was sent
    bool completed;
  };

  struct State {
    // Coredump partition: empty means blank
    std::string dump;
    esp_err_t dumpGetError   = ESP_OK;  // Instead of looking at `dump`
    esp_err_t dumpCheckError = ESP_OK;
    int dumpErases           = 0;

    // HTTP. `beforeChunk` runs on the upload task before each chunk is asked for.
    std::vector<Request> requests;
    bool httpFails = false;
    std::function<void(std::size_t offset)> beforeChunk;

    // Upload task
    bool taskCreateFails = false;
    int taskCreates      = 0;
  };
  extern State g;

  // Sends a line through the installed log tap, as OS_LOG* does.
  void Log(char level, const char* message);
}  // namespace Fakes
