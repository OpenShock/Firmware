#pragma once

// http's client, reduced to what Uploader.cpp uses. Fakes::Http decides what a request does with its body.
#include "util/FunctionRef.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>

namespace OpenShock::HTTP {
  enum class RequestResult : uint8_t {
    Success,
    RequestFailed,
  };

  template<typename T>
  struct Response {
    RequestResult result;
    uint16_t code;
    T data;
    const char* ResultToString() const { return result == RequestResult::Success ? "Success" : "RequestFailed"; }
  };

  using UploadCallback = Util::FunctionRef<int(std::size_t offset, uint8_t* buffer, std::size_t capacity)>;

  class Client {
  public:
    Response<std::size_t> Upload(std::string_view url, const std::map<std::string, std::string>& headers, std::size_t contentLength, UploadCallback uploadCallback, std::span<const uint16_t> acceptedCodes, uint32_t timeoutMs);
  };
}  // namespace OpenShock::HTTP
