#include "captiveportal/PortalCloseHandler.h"

#include "captiveportal/HttpUtils.h"
#include "captiveportal/Manager.h"
#include "CommandHandler.h"
#include "http/ContentTypes.h"

using namespace OpenShock;

esp_err_t CaptivePortal::HandlePortalClose(httpd_req_t* req)
{
  if (!CommandHandler::Ok()) {
    return sendResp(req, S503, HTTP::ContentType::JSON, "{\"error\":\"RfUnavailable\"}");
  }
  if (CaptivePortal::IsAlwaysEnabled()) {
    return sendResp(req, "409 Conflict", HTTP::ContentType::JSON, "{\"error\":\"PortalAlwaysEnabled\"}");
  }
  CaptivePortal::SetUserDone();
  return sendResp(req, S200, nullptr, {});
}
