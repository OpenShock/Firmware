#include "unity.h"

#include "captiveportal/HttpUtils.h"
#include "captiveportal/Manager.h"
#include "captiveportal/PortalCloseHandler.h"
#include "CommandHandler.h"
#include "fake_httpd.h"

using namespace OpenShock;

static bool s_rfReady       = true;
static int s_closeCalls     = 0;
static bool s_alwaysEnabled = false;

bool CaptivePortal::IsAlwaysEnabled()
{
  return s_alwaysEnabled;
}

bool CommandHandler::Ok()
{
  return s_rfReady;
}
void CaptivePortal::SetUserDone()
{
  ++s_closeCalls;
}

static void postClose()
{
  FakeHttpd::Reset();
  CaptivePortal::registerHandler<CaptivePortal::HandlePortalClose>(FakeHttpd::Handle(), "/api/portal/close", HTTP_POST, nullptr);
  httpd_req_t req;
  req.method = HTTP_POST;
  TEST_ASSERT_EQUAL(ESP_OK, FakeHttpd::Routes.front().handler(&req));
}

TEST_CASE("Closing the portal is refused, and not remembered, without a working RF transmitter", "[portal][close]")
{
  s_closeCalls = 0;
  s_rfReady    = false;
  postClose();
  TEST_ASSERT_EQUAL_STRING("503 Service Unavailable", FakeHttpd::Status.c_str());
  TEST_ASSERT_EQUAL_STRING("{\"error\":\"RfUnavailable\"}", FakeHttpd::Body.c_str());
  TEST_ASSERT_EQUAL(0, s_closeCalls);

  s_rfReady = true;
  postClose();
  TEST_ASSERT_EQUAL_STRING("200 OK", FakeHttpd::Status.c_str());
  TEST_ASSERT_EQUAL_STRING("", FakeHttpd::Body.c_str());
  TEST_ASSERT_EQUAL(1, s_closeCalls);
}

TEST_CASE("Always enabled portals reject close without remembering it", "[portal][close]")
{
  s_closeCalls    = 0;
  s_rfReady       = true;
  s_alwaysEnabled = true;
  postClose();
  s_alwaysEnabled = false;
  TEST_ASSERT_EQUAL_STRING("409 Conflict", FakeHttpd::Status.c_str());
  TEST_ASSERT_EQUAL_STRING("{\"error\":\"PortalAlwaysEnabled\"}", FakeHttpd::Body.c_str());
  TEST_ASSERT_EQUAL(0, s_closeCalls);
}
