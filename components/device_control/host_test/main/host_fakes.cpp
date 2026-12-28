// Fakes for everything device_control's CommandHandler/RFTransmitter touch outside
// the component. The ESP-IDF APIs (FreeRTOS queues, tasks and semaphores, RMT,
// esp_event, esp_timer) are ESP-IDF's own CMock mocks with the callbacks below
// installed; config, TaskUtils and EStopManager are plain fake definitions.
#include "host_fakes.h"

#include "unity.h"

#include "estop/EStopManager.h"
#include "util/TaskUtils.h"

#include <driver/rmt_encoder.h>
#include <driver/rmt_tx.h>

// CMock generates C headers without C++ linkage guards.
extern "C" {
#include "Mockesp_event.h"
#include "Mockesp_timer.h"
#include "Mockgpio.h"
#include "Mockqueue.h"
#include "Mockrmt_common.h"
#include "Mockrmt_encoder.h"
#include "Mockrmt_tx.h"
#include "Mocktask.h"
}

#include <algorithm>
#include <cstring>
#include <deque>
#include <memory>
#include <string>

namespace {
  // Behind a QueueHandle_t: either a queue or (xSemaphoreCreateMutex) a mutex.
  struct FakeQueue {
    bool isMutex;
    size_t length;
    size_t itemSize;
    std::deque<std::vector<uint8_t>> items;
    bool held;  // Mutex only
  };

  // Behind a TaskHandle_t.
  struct FakeTask {
    TaskFunction_t fn;
    void* arg;
    std::string name;
    bool stopped;
  };

  FakeQueue* AsQueue(QueueHandle_t handle)
  {
    return reinterpret_cast<FakeQueue*>(handle);
  }
  QueueHandle_t AsHandle(FakeQueue* queue)
  {
    return reinterpret_cast<QueueHandle_t>(queue);
  }
  FakeTask* AsTask(TaskHandle_t handle)
  {
    return reinterpret_cast<FakeTask*>(handle);
  }

  int64_t TicksToMs(TickType_t ticks)
  {
    return static_cast<int64_t>(ticks) * portTICK_PERIOD_MS;
  }
}  // namespace

namespace HostFake {
  int64_t Now = 1'000'000;
  EStopSwitch EStopped;
  int64_t RmtFrameMs              = 10;
  bool FailPinSave                = false;
  bool FailRmtChannel             = false;
  bool FailSkewSave               = false;
  bool FailKeepAliveSave          = false;
  bool FailEStopSave              = false;
  bool FailRmtEnable              = false;
  bool RmtTimeout                 = false;
  int LiveRmtChannels             = 0;
  bool FailTaskCreate             = false;
  TickType_t LastQueueSendTimeout = 0;
  std::function<void()> OnConfigSave;
  std::function<int()> OnGpioSample;
  std::vector<OpenShock::EStopState> EStopEvents;
  TickType_t LastEStopPostTimeout = 0;
  std::vector<gpio_num_t> ConfiguredPins;
  std::vector<gpio_num_t> ReleasedPins;
  std::function<void()> OnStopTask;
  bool FailRmtTransmit = false;
  int TaskDelays       = 0;
  std::vector<Transmission> Transmissions;
  std::function<void()> OnIdle;
  std::function<void()> OnRmtEnable;
  std::function<void()> OnTransmit;
  OpenShock::Config::RFConfig RfConfig    = {.txPin = static_cast<gpio_num_t>(4), .keepAliveEnabled = false};
  OpenShock::Config::EStopConfig EStopCfg = {.enabled = false, .gpioPin = GPIO_NUM_NC};
  esp_event_handler_t EStopHandler        = nullptr;
  int ActivityPosts                       = 0;
  bool FailEventPost                      = false;

  static std::vector<FakeQueue*> s_liveQueues;  // Queues only; mutexes are not counted
  static std::vector<std::unique_ptr<FakeTask>> s_tasks;
  // Per thread, so a test can stop a task from a second thread while RunTask() runs it
  static thread_local FakeTask* s_runningTask = nullptr;  // Set while RunTask() runs a task body
  static thread_local int s_idleBudget        = 0;        // Only consulted while s_runningTask is set

  void Reset()
  {
    EStopped          = false;
    EStopCfg          = {.enabled = false, .gpioPin = GPIO_NUM_NC};
    RmtFrameMs        = 10;
    FailPinSave       = false;
    FailRmtChannel    = false;
    FailSkewSave      = false;
    FailKeepAliveSave = false;
    FailEStopSave     = false;
    FailRmtEnable     = false;
    RmtTimeout        = false;
    FailTaskCreate    = false;
    OnConfigSave      = nullptr;
    OnGpioSample      = nullptr;
    OnStopTask        = nullptr;
    EStopEvents.clear();
    ConfiguredPins.clear();
    ReleasedPins.clear();
    FailRmtTransmit = false;
    TaskDelays      = 0;
    ActivityPosts   = 0;
    FailEventPost   = false;
    Transmissions.clear();
    OnIdle      = nullptr;
    OnRmtEnable = nullptr;
    OnTransmit  = nullptr;
  }

  size_t QueueLength(QueueHandle_t queue)
  {
    return AsQueue(queue)->items.size();
  }

  size_t LiveQueueCount()
  {
    return s_liveQueues.size();
  }

  QueueHandle_t NewestQueue()
  {
    return s_liveQueues.empty() ? nullptr : AsHandle(s_liveQueues.back());
  }

  TaskHandle_t FindTask(const char* namePrefix)
  {
    for (auto it = s_tasks.rbegin(); it != s_tasks.rend(); ++it) {
      if (!(*it)->stopped && (*it)->name.rfind(namePrefix, 0) == 0) {
        return reinterpret_cast<TaskHandle_t>(it->get());
      }
    }

    return nullptr;
  }

  bool TaskStopped(TaskHandle_t task)
  {
    return AsTask(task)->stopped;
  }

  bool RunTask(TaskHandle_t task, int idleBudget)
  {
    FakeTask* fakeTask = AsTask(task);

    s_runningTask = fakeTask;
    s_idleBudget  = idleBudget;
    bool returned = false;
    try {
      fakeTask->fn(fakeTask->arg);
      returned = true;
    }
    catch (const TaskBlocked&) {
    }
    s_runningTask = nullptr;
    s_idleBudget  = 0;

    return returned;
  }
}  // namespace HostFake

using namespace HostFake;

// --- FreeRTOS queues and mutexes (tools/mocks/freertos: Mockqueue.h) ---

static QueueHandle_t fakeQueueGenericCreate(const UBaseType_t length, const UBaseType_t itemSize, const uint8_t, int)
{
  auto* queue = new FakeQueue {.isMutex = false, .length = length, .itemSize = itemSize, .items = {}, .held = false};
  s_liveQueues.push_back(queue);
  return AsHandle(queue);
}

static QueueHandle_t fakeQueueCreateMutex(const uint8_t, int)
{
  return AsHandle(new FakeQueue {.isMutex = true, .length = 1, .itemSize = 0, .items = {}, .held = false});
}

// SimpleMutex uses the static variant; the fake ignores the storage, and vQueueDelete frees the fake as usual.
static QueueHandle_t fakeQueueCreateMutexStatic(const uint8_t type, StaticQueue_t*, int numCalls)
{
  return fakeQueueCreateMutex(type, numCalls);
}

// xQueueSend, and xSemaphoreGive on a mutex.
static BaseType_t fakeQueueGenericSend(QueueHandle_t handle, const void* const item, TickType_t ticksToWait, const BaseType_t position, int)
{
  FakeQueue* queue = AsQueue(handle);
  if (queue->isMutex) {
    if (!queue->held) {
      return pdFALSE;  // Giving a mutex nobody holds
    }
    queue->held = false;
    return pdTRUE;
  }

  LastQueueSendTimeout = ticksToWait;
  if (queue->items.size() >= queue->length) {
    return pdFALSE;
  }

  const auto* bytes = static_cast<const uint8_t*>(item);
  if (position == queueSEND_TO_FRONT) {
    queue->items.emplace(queue->items.begin(), bytes, bytes + queue->itemSize);
  } else {
    queue->items.emplace_back(bytes, bytes + queue->itemSize);
  }
  return pdTRUE;
}

// xSemaphoreTake. Everything runs on the test thread, so a held mutex can only be
// released by whoever is blocked on it: waiting would deadlock on the device.
static BaseType_t fakeQueueSemaphoreTake(QueueHandle_t handle, TickType_t ticksToWait, int)
{
  FakeQueue* mutex = AsQueue(handle);
  if (!mutex->held) {
    mutex->held = true;
    return pdTRUE;
  }

  if (ticksToWait == portMAX_DELAY) {
    TEST_FAIL_MESSAGE("xSemaphoreTake(portMAX_DELAY) on a mutex that is already held would deadlock");
  }

  Now += TicksToMs(ticksToWait);
  return pdFALSE;
}

static BaseType_t fakeQueueReceive(QueueHandle_t handle, void* const buffer, TickType_t ticksToWait, int)
{
  FakeQueue* queue = AsQueue(handle);

  if (queue->items.empty()) {
    if (s_runningTask == nullptr) {
      // The test thread itself (e.g. RFTransmitter::destroy() draining its queue).
      if (ticksToWait == portMAX_DELAY) {
        TEST_FAIL_MESSAGE("xQueueReceive(portMAX_DELAY) on an empty queue outside a task would block forever");
      }
      Now += TicksToMs(ticksToWait);
      return pdFALSE;
    }

    if (s_idleBudget <= 0) {
      throw TaskBlocked {};
    }
    s_idleBudget--;

    if (OnIdle) {
      OnIdle();
    }

    if (queue->items.empty()) {
      if (ticksToWait == portMAX_DELAY) {
        throw TaskBlocked {};
      }

      // A zero-timeout poll still takes a moment; without this a polling loop would never see time pass.
      Now += ticksToWait == 0 ? 1 : TicksToMs(ticksToWait);
      return pdFALSE;
    }
  }

  std::memcpy(buffer, queue->items.front().data(), queue->itemSize);
  queue->items.pop_front();
  return pdTRUE;
}

static BaseType_t fakeQueueGenericReset(QueueHandle_t handle, BaseType_t, int)
{
  AsQueue(handle)->items.clear();
  return pdPASS;
}

static void fakeQueueDelete(QueueHandle_t handle, int)
{
  FakeQueue* queue = AsQueue(handle);
  s_liveQueues.erase(std::remove(s_liveQueues.begin(), s_liveQueues.end(), queue), s_liveQueues.end());
  delete queue;
}

// --- FreeRTOS tasks (Mocktask.h). Task creation goes through the TaskUtils fake below. ---

static void fakeTaskDelay(const TickType_t ticks, int)
{
  ++TaskDelays;
  Now += TicksToMs(ticks);
}

static TickType_t fakeTaskGetTickCount(int)
{
  return static_cast<TickType_t>(Now / portTICK_PERIOD_MS);
}

// As FreeRTOS: no wait when the wake time already passed, but the wake time still only moves on by one period
static BaseType_t fakeTaskDelayUntil(TickType_t* const previousWake, const TickType_t increment, int)
{
  *previousWake += increment;
  int64_t wait = TicksToMs(*previousWake) - Now;
  if (wait <= 0) {
    return pdFALSE;
  }
  Now += wait;
  return pdTRUE;
}

// ManagedTask wakes a task it stops with a notification; fake tasks only run inside RunTask(), so there is nothing to wake.
static BaseType_t fakeTaskGenericNotify(TaskHandle_t, UBaseType_t, uint32_t, eNotifyAction, uint32_t*, int)
{
  return pdPASS;
}

// --- esp_timer (tools/mocks/esp_timer), behind Temporal.h's micros()/millis() ---

static int64_t fakeTimerGetTime(int)
{
  return Now * 1000;
}

// --- RMT (tools/mocks/driver) ---

struct rmt_channel_t {
  gpio_num_t pin;
};

static esp_err_t fakeRmtNewTxChannel(const rmt_tx_channel_config_t* config, rmt_channel_handle_t* ret_chan, int)
{
  if (FailRmtChannel) {
    return ESP_FAIL;
  }

  *ret_chan = new rmt_channel_t {.pin = config->gpio_num};
  ++LiveRmtChannels;
  return ESP_OK;
}

static esp_err_t fakeRmtEnable(rmt_channel_handle_t, int)
{
  if (OnRmtEnable) {
    OnRmtEnable();
  }
  return FailRmtEnable ? ESP_FAIL : ESP_OK;
}

static esp_err_t fakeRmtDisable(rmt_channel_handle_t, int)
{
  return ESP_OK;
}

static esp_err_t fakeRmtDelChannel(rmt_channel_handle_t channel, int)
{
  delete channel;
  --LiveRmtChannels;
  return ESP_OK;
}

static esp_err_t fakeRmtNewCopyEncoder(const rmt_copy_encoder_config_t*, rmt_encoder_handle_t* ret_encoder, int)
{
  *ret_encoder = new rmt_encoder_t {};
  return ESP_OK;
}

static esp_err_t fakeRmtDelEncoder(rmt_encoder_handle_t encoder, int)
{
  delete encoder;
  return ESP_OK;
}

static esp_err_t fakeRmtTransmit(rmt_channel_handle_t, rmt_encoder_handle_t, const void* payload, size_t payload_bytes, const rmt_transmit_config_t*, int)
{
  if (FailRmtTransmit) {
    return ESP_ERR_INVALID_STATE;
  }

  const auto* symbols = static_cast<const rmt_symbol_word_t*>(payload);

  Transmission tx {.at = Now, .symbols = {}};
  for (size_t i = 0; i < payload_bytes / sizeof(rmt_symbol_word_t); i++) {
    tx.symbols.push_back(symbols[i].val);
  }
  Transmissions.push_back(std::move(tx));

  if (OnTransmit) {
    OnTransmit();
  }

  return ESP_OK;
}

static esp_err_t fakeRmtTxWaitAllDone(rmt_channel_handle_t, int, int)
{
  if (RmtTimeout) {
    Now += 100;
    return ESP_ERR_TIMEOUT;
  }
  Now += RmtFrameMs;
  return ESP_OK;
}

// --- GPIO (tools/mocks/driver) ---

static esp_err_t fakeGpioConfig(const gpio_config_t* config, int)
{
  ConfiguredPins.push_back(static_cast<gpio_num_t>(__builtin_ctzll(config->pin_bit_mask)));
  return ESP_OK;
}

static esp_err_t fakeGpioResetPin(gpio_num_t pin, int)
{
  ReleasedPins.push_back(pin);
  return ESP_OK;
}

static int fakeGpioGetLevel(gpio_num_t, int)
{
  return OnGpioSample ? OnGpioSample() : 1;
}

// --- esp_event (tools/mocks/esp_event) ---

static esp_err_t fakeEventHandlerRegister(esp_event_base_t, int32_t event_id, esp_event_handler_t event_handler, void*, int)
{
  if (event_id == OPENSHOCK_EVENT_ESTOP_STATE_CHANGED) {
    EStopHandler = event_handler;
  }
  return ESP_OK;
}

static esp_err_t fakeEventPost(esp_event_base_t event_base, int32_t event_id, const void* data, size_t, TickType_t timeout, int)
{
  const bool isEStop = event_base == OPENSHOCK_EVENTS && event_id == OPENSHOCK_EVENT_ESTOP_STATE_CHANGED;
  if (isEStop) {
    LastEStopPostTimeout = timeout;
  }
  if (FailEventPost) {
    return ESP_FAIL;
  }
  if (event_base == OPENSHOCK_EVENTS && event_id == OPENSHOCK_EVENT_DEVICE_ACTIVITY) {
    ++ActivityPosts;
  }
  if (isEStop) {
    EStopEvents.push_back(*static_cast<const OpenShock::EStopState*>(data));
  }
  return ESP_OK;
}

// Installed before any C++ static constructor runs: CommandHandler.cpp's static
// SimpleMutexes call xSemaphoreCreateMutexStatic during static initialization.
__attribute__((constructor(101))) static void installMockCallbacks()
{
  xQueueGenericCreate_Stub(fakeQueueGenericCreate);
  xQueueCreateMutex_Stub(fakeQueueCreateMutex);
  xQueueCreateMutexStatic_Stub(fakeQueueCreateMutexStatic);
  xQueueGenericSend_Stub(fakeQueueGenericSend);
  xQueueSemaphoreTake_Stub(fakeQueueSemaphoreTake);
  xQueueReceive_Stub(fakeQueueReceive);
  xQueueGenericReset_Stub(fakeQueueGenericReset);
  vQueueDelete_Stub(fakeQueueDelete);
  vTaskDelay_Stub(fakeTaskDelay);
  xTaskGenericNotify_Stub(fakeTaskGenericNotify);
  xTaskGetTickCount_Stub(fakeTaskGetTickCount);
  xTaskDelayUntil_Stub(fakeTaskDelayUntil);

  gpio_config_Stub(fakeGpioConfig);
  gpio_reset_pin_Stub(fakeGpioResetPin);
  gpio_get_level_Stub(fakeGpioGetLevel);

  esp_timer_get_time_Stub(fakeTimerGetTime);

  rmt_new_tx_channel_Stub(fakeRmtNewTxChannel);
  rmt_enable_Stub(fakeRmtEnable);
  rmt_disable_Stub(fakeRmtDisable);
  rmt_del_channel_Stub(fakeRmtDelChannel);
  rmt_new_copy_encoder_Stub(fakeRmtNewCopyEncoder);
  rmt_del_encoder_Stub(fakeRmtDelEncoder);
  rmt_transmit_Stub(fakeRmtTransmit);
  rmt_tx_wait_all_done_Stub(fakeRmtTxWaitAllDone);

  esp_event_handler_register_Stub(fakeEventHandlerRegister);
  esp_event_post_Stub(fakeEventPost);
}

// --- TaskUtils (common's util/TaskUtils.h): record tasks instead of starting them ---

BaseType_t OpenShock::TaskUtils::TaskCreateUniversal(TaskFunction_t pvTaskCode, const char* const pcName, const uint32_t, void* const pvParameters, UBaseType_t, TaskHandle_t* const pvCreatedTask, const BaseType_t)
{
  if (FailTaskCreate) {
    return pdFAIL;
  }
  s_tasks.push_back(std::make_unique<FakeTask>(FakeTask {.fn = pvTaskCode, .arg = pvParameters, .name = pcName, .stopped = false}));
  if (pvCreatedTask != nullptr) {
    *pvCreatedTask = reinterpret_cast<TaskHandle_t>(s_tasks.back().get());
  }
  return pdPASS;
}

BaseType_t OpenShock::TaskUtils::TaskCreateExpensive(TaskFunction_t pvTaskCode, const char* const pcName, const uint32_t usStackDepth, void* const pvParameters, UBaseType_t uxPriority, TaskHandle_t* const pvCreatedTask)
{
  return TaskCreateUniversal(pvTaskCode, pcName, usStackDepth, pvParameters, uxPriority, pvCreatedTask, 1);
}

// No task watchdog on the host
bool OpenShock::TaskUtils::WatchdogSubscribe()
{
  return true;
}
void OpenShock::TaskUtils::WatchdogFeed()
{
}
void OpenShock::TaskUtils::WatchdogUnsubscribe()
{
}

void OpenShock::TaskUtils::TaskExiting(TaskExitFlag& exited)
{
  exited.store(true, std::memory_order_relaxed);
}

void OpenShock::TaskUtils::StopTask(TaskHandle_t taskHandle, TaskExitFlag& exited, const char*, const char*, TickType_t)
{
  if (OnStopTask) {
    OnStopTask();
  }
  if (taskHandle != nullptr) {
    AsTask(taskHandle)->stopped = true;
  }
  exited.store(true, std::memory_order_relaxed);
}

// --- Config ---

template<typename T>
static bool fakeSave(bool fail, T& field, T value)
{
  if (OnConfigSave) {
    OnConfigSave();
  }
  if (fail) {
    return false;
  }
  field = value;
  return true;
}

OpenShock::Config::RFConfig OpenShock::Config::GetRFConfig()
{
  return RfConfig;
}

gpio_num_t OpenShock::Config::GetRFConfigTxPin()
{
  return RfConfig.txPin;
}

bool OpenShock::Config::SetRFConfigTxPin(gpio_num_t txPin)
{
  return fakeSave(FailPinSave, RfConfig.txPin, txPin);
}

bool OpenShock::Config::SetRFConfigSkewUs(int skewUs)
{
  return fakeSave(FailSkewSave, RfConfig.skewUs, static_cast<int8_t>(skewUs));
}

bool OpenShock::Config::GetRFConfigKeepAliveEnabled()
{
  return RfConfig.keepAliveEnabled;
}

bool OpenShock::Config::SetRFConfigKeepAliveEnabled(bool enabled)
{
  return fakeSave(FailKeepAliveSave, RfConfig.keepAliveEnabled, enabled);
}

OpenShock::Config::EStopConfig OpenShock::Config::GetEStopConfig()
{
  return EStopCfg;
}

bool OpenShock::Config::SetEStopConfig(const EStopConfig& config)
{
  return fakeSave(FailEStopSave, EStopCfg, config);
}

gpio_num_t OpenShock::Config::GetEStopGpioPin()
{
  return EStopCfg.gpioPin;
}

bool OpenShock::Config::SetEStopGpioPin(gpio_num_t gpioPin)
{
  return fakeSave(FailEStopSave, EStopCfg.gpioPin, gpioPin);
}

bool OpenShock::Config::GetEStopEnabled()
{
  return EStopCfg.enabled;
}

bool OpenShock::Config::SetEStopEnabled(bool enabled)
{
  return fakeSave(FailEStopSave, EStopCfg.enabled, enabled);
}

bool OpenShock::Config::GetEStopLatching()
{
  return EStopCfg.latching;
}

bool OpenShock::Config::SetEStopLatching(bool latching)
{
  return fakeSave(FailEStopSave, EStopCfg.latching, latching);
}

// --- EStopManager, as CommandHandler and RFTransmitter see it (the real one is tested as RealEStopManager) ---

bool OpenShock::EStopManager::Init()
{
  return true;
}

bool OpenShock::EStopManager::SetEStopEnabled(bool)
{
  return true;
}

bool OpenShock::EStopManager::SetEStopPin(gpio_num_t)
{
  return true;
}

bool OpenShock::EStopManager::IsEStopped()
{
  return EStopped;
}

uint32_t OpenShock::EStopManager::ActivationCount()
{
  return EStopped.count();
}

int64_t OpenShock::EStopManager::LastEStopped()
{
  return EStopped ? Now : 0;
}

void OpenShock::EStopManager::SoftwareTrigger()
{
  EStopped = true;
}
