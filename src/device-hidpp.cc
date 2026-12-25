// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "device-hidpp.h"

#include "deviceinput.h"
#include "enum-helper.h"
#include "log.h"

#include <algorithm>
#include <cerrno>

#include <unistd.h>

namespace projecteur {
namespace {
  using log::Category;
  using namespace std::chrono_literals;

  // The HAPTIC feature uses a percentage, while Projecteur's existing vibration
  // interface uses the original Spotlight's byte-sized intensity.
  constexpr uint8_t hapticLevelFromIntensity(uint8_t intensity)
  {
    return static_cast<uint8_t>((static_cast<uint16_t>(intensity) * 100U + 127U) / 255U);
  }

  static_assert(hapticLevelFromIntensity(0) == 0);
  static_assert(hapticLevelFromIntensity(128) == 50);
  static_assert(hapticLevelFromIntensity(255) == 100);

  /// Logs the result of a single USB receiver initialization step.
  auto receiverInitStepLogger(int step)
  {
    return [step](HidppConnectionInterface::MsgResult result, hidpp::Message&& /* msg */) {
      if (result == HidppConnectionInterface::MsgResult::Ok) { return; }
      log::warning(Category::Hid, "Usb receiver init error; step {}: {}", step, toString(result));
    };
  }

  void logInitFeatureResults(const std::map<hidpp::FeatureCode, HidppConnectionInterface::MsgResult>& resultMap)
  {
    for (const auto& [feature, result] : resultMap) {
      log::debug(Category::Hid, "InitFeature result {} => {}", toString(feature), toString(result));
    }
  }
} // namespace

// -------------------------------------------------------------------------------------------------
SubHidppConnection::SubHidppConnection(SubHidrawConnection::Token token,
                                       const DeviceId& id, const DeviceScan::SubDevice& sd)
  : SubHidrawConnection(token, id, sd)
  , m_featureSet(this)
  , m_requestCleanupTimer(500ms)
{
  // A Bolt receiver can have the presenter paired in any of its six slots.
  // Other supported connections have historically used slot 1.
  m_deviceIndexKnown = id.busType != BusType::Usb || id.productId != 0xc548;

  m_requestCleanupTimer.timeout.connect([this]() { clearTimedOutRequests(); });
}

// -------------------------------------------------------------------------------------------------
SubHidppConnection::~SubHidppConnection() = default;

// -------------------------------------------------------------------------------------------------
const char* toString(SubHidppConnection::ReceiverState s, bool withClass)
{
  using ReceiverState = SubHidppConnection::ReceiverState;
  switch (s) {
    ENUM_CASE_STRINGIFY3(ReceiverState, Uninitialized, withClass);
    ENUM_CASE_STRINGIFY3(ReceiverState, Initializing, withClass);
    ENUM_CASE_STRINGIFY3(ReceiverState, Initialized, withClass);
    ENUM_CASE_STRINGIFY3(ReceiverState, Error, withClass);
  }
  return "ReceiverState::(unknown)";
}

// -------------------------------------------------------------------------------------------------
const char* toString(SubHidppConnection::PresenterState s, bool withClass)
{
  using PresenterState = SubHidppConnection::PresenterState;
  switch (s) {
    ENUM_CASE_STRINGIFY3(PresenterState, Uninitialized, withClass);
    ENUM_CASE_STRINGIFY3(PresenterState, Uninitialized_Offline, withClass);
    ENUM_CASE_STRINGIFY3(PresenterState, Initializing, withClass);
    ENUM_CASE_STRINGIFY3(PresenterState, Initialized_Online, withClass);
    ENUM_CASE_STRINGIFY3(PresenterState, Initialized_Offline, withClass);
    ENUM_CASE_STRINGIFY3(PresenterState, Error, withClass);
  }
  return "PresenterState::(unknown)";
}

// -------------------------------------------------------------------------------------------------
ssize_t SubHidppConnection::sendData(std::vector<uint8_t> data) {
  return sendData(hidpp::Message(std::move(data)));
}

// -------------------------------------------------------------------------------------------------
ssize_t SubHidppConnection::sendData(hidpp::Message msg)
{
  constexpr ssize_t errorResult = -1;
  if (!msg.isValid()) {
    return errorResult;
  }

  // If the message has the device index 0xff it is meant for USB dongle.
  // We should not be send it, when the device is connected via bluetooth.
  //
  // The Logitech Spotlight (USB) can receive data in two different lengths:
  //   1. Short (7 byte long starting with 0x10)
  //   2. Long (20 byte long starting with 0x11)
  // However, the bluetooth connection only accepts data in long (20 byte) messages.

  if (busType() == BusType::Bluetooth)
  {
    if (msg.deviceIndex() == hidpp::DeviceIndex::DefaultDevice) {
      log::warning(Category::Hid,
                   "Invalid message device index in data '{}' for device connected via bluetooth.",
                   msg.hex());
      return errorResult;
    }

    // For bluetooth always convert to a long message if we have a short message
    msg.convertToLong();
  }

  return SubHidrawConnection::sendData(msg.data(), msg.size());
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::sendData(std::vector<uint8_t> data, SendResultCallback resultCb) {
  sendData(hidpp::Message(std::move(data)), std::move(resultCb));
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::sendData(hidpp::Message msg, SendResultCallback resultCb)
{
  postSelf([this, msg = std::move(msg), cb = std::move(resultCb)]() mutable {
    // Check for valid message format
    if (!msg.isValid()) {
      if (cb) { cb(MsgResult::InvalidFormat); }
      return;
    }

    if (busType() == BusType::Bluetooth) {
      // For bluetooth always convert to a long message if we have a short message
      msg.convertToLong();
    }

    const auto result = SubHidrawConnection::sendData(msg.data(), msg.size());
    if (cb) {
      const bool success = (result >= 0 && static_cast<size_t>(result) == msg.size());
      cb(success ? MsgResult::Ok : MsgResult::WriteError);
    }
  });
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::sendRequest(std::vector<uint8_t> data, RequestResultCallback responseCb) {
  sendRequest(hidpp::Message(std::move(data)), std::move(responseCb));
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::sendRequest(hidpp::Message msg, RequestResultCallback responseCb)
{
  postSelf([this, msg = std::move(msg), cb = std::move(responseCb)]() mutable
  {
    // Check for valid message format
    if (!msg.isValid()) {
      if (cb) { cb(MsgResult::InvalidFormat, hidpp::Message()); }
      return;
    }

    // Device index sanity check
    const auto index = msg.deviceIndex();
    const bool validDeviceIndex =
      index == hidpp::DeviceIndex::CordedDevice
      || index == hidpp::DeviceIndex::DefaultDevice
      || (index >= hidpp::DeviceIndex::WirelessDevice1
          && index <= hidpp::DeviceIndex::WirelessDevice6);

    if (!validDeviceIndex)
    {
      log::warning(Category::Hid, "Invalid device index ({}) in message for '{}'",
                   msg.deviceIndex(), path());
      if (cb) { cb(MsgResult::InvalidFormat, hidpp::Message()); }
      return;
    }

    if (busType() == BusType::Bluetooth) {
      // For bluetooth always convert to a long message if we have a short message
      msg.convertToLong();
    }

    sendData(msg, makeSafeCallback([this, msg](MsgResult result)
    {
      // If data was sent successfully the request will be handled when the reply arrives or
      // the request times out -> return
      if (result == MsgResult::Ok) { return; }

      // error result, find our message in the request list
      const auto it = std::ranges::find_if(m_requests, [&msg](const RequestEntry& entry) {
        return entry.request == msg;
      });

      if (it == m_requests.end()) {
        log::debug(Category::Hid, "Send request write error without matching request queue entry.");
        return;
      }

      auto callBack = std::move(it->callBack);
      m_requests.erase(it);
      if (callBack) { callBack(result, hidpp::Message()); }
    }));

    constexpr auto hidppMsgTimeout = 4000ms;

    // Place request in request list with a timeout
    m_requests.emplace_back(RequestEntry{
      std::move(msg), std::chrono::steady_clock::now() + hidppMsgTimeout, std::move(cb)});

    // Run cleanup timer if not already active
    if (!m_requestCleanupTimer.isActive()) { m_requestCleanupTimer.start(); }
  });
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::sendDataBatch(DataBatch dataBatch, DataBatchResultCallback cb,
                                       bool continueOnError)
{
  std::vector<MsgResult> results;
  results.reserve(dataBatch.size());
  sendDataBatch(std::move(dataBatch), std::move(cb), continueOnError, std::move(results));
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::sendDataBatch(DataBatch dataBatch, DataBatchResultCallback cb,
                                       bool continueOnError, std::vector<MsgResult> results)
{
  postSelf([this, batch = std::move(dataBatch), batchCb = std::move(cb),
            results = std::move(results), coe = continueOnError]() mutable
  {
    if (batch.empty()) {
      if (batchCb) { batchCb(std::move(results)); }
      return;
    }

    // Get item from queue and pop
    DataBatchItem queueItem(std::move(batch.front()));
    batch.pop();

    // Process queue item
    sendData(std::move(queueItem.message), makeSafeCallback(
    [this, batch = std::move(batch), results = std::move(results), coe,
     batchCb = std::move(batchCb), resultCb = std::move(queueItem.callback)]
    (MsgResult result) mutable
    {
      // Add result to results vector
      results.push_back(result);
      // If a result callback is set invoke it
      if (resultCb) { resultCb(result); }

      // If batch is empty or we got an error result and don't want to continue on
      // error (coe)
      if (batch.empty() || (result != MsgResult::Ok && !coe)) {
        if (batchCb) { batchCb(std::move(results)); }
        return;
      }

      // continue processing the rest of the batch
      sendDataBatch(std::move(batch), std::move(batchCb), coe, std::move(results));
    }));
  });
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::sendRequestBatch(RequestBatch requestBatch, RequestBatchResultCallback cb,
                                          bool continueOnError)
{
  std::vector<MsgResult> results;
  results.reserve(requestBatch.size());
  sendRequestBatch(std::move(requestBatch), std::move(cb), continueOnError, std::move(results));
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::sendRequestBatch(RequestBatch requestBatch, RequestBatchResultCallback cb,
                                          bool continueOnError, std::vector<MsgResult> results)
{
  postSelf([this, batch = std::move(requestBatch), batchCb = std::move(cb),
            results = std::move(results), coe = continueOnError]() mutable
  {
    if (batch.empty()) {
      if (batchCb) { batchCb(std::move(results)); }
      return;
    }

    // Get item from queue and pop
    RequestBatchItem queueItem(std::move(batch.front()));
    batch.pop();

    // Process queue item
    sendRequest(std::move(queueItem.message), makeSafeCallback(
    [this, batch = std::move(batch), results = std::move(results), coe,
     batchCb = std::move(batchCb), resultCb = std::move(queueItem.callback)]
    (MsgResult result, hidpp::Message&& replyMessage) mutable
    {
      // Add result to results vector
      results.push_back(result);
      // If a result callback is set invoke it
      if (resultCb) { resultCb(result, std::move(replyMessage)); }

      // If batch is empty or we got an error result and don't want to continue on
      // error (coe)
      if (batch.empty() || (result != MsgResult::Ok && !coe)) {
        if (batchCb) { batchCb(std::move(results)); }
        return;
      }

      // continue processing the rest of the batch
      sendRequestBatch(std::move(batch), std::move(batchCb), coe, std::move(results));
    }, true));
  });
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::registerNotificationCallback(const void* owner, uint8_t featureIndex,
                                                      NotificationCallback cb, uint8_t function)
{
  if (owner == nullptr || !cb) { return; }

  postSelf([this, owner, featureIndex, function, cb = std::move(cb)]() mutable
  {
    m_notificationSubscribers[featureIndex].emplace_back(Subscriber{owner, function, std::move(cb)});
  });
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::registerNotificationCallback(const void* owner, hidpp::Notification n,
                                                      NotificationCallback cb, uint8_t function)
{
  registerNotificationCallback(owner, to_integral(n), std::move(cb), function);
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::unregisterNotificationCallback(const void* owner, uint8_t featureIndex,
                                                        uint8_t function)
{
  postSelf([this, owner, featureIndex, function]() {
    m_notificationSubscribers[featureIndex].remove_if([owner, function](const Subscriber& item) {
      return item.owner == owner && (function > 15 || item.function == function);
    });
  });
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::unregisterNotificationCallback(const void* owner, hidpp::Notification n,
                                                        uint8_t function)
{
  unregisterNotificationCallback(owner, to_integral(n), function);
}

// -------------------------------------------------------------------------------------------------
std::shared_ptr<SubHidppConnection> SubHidppConnection::create(const DeviceScan::SubDevice& sd,
                                                               const DeviceConnection& dc)
{
  auto devfd = openHidrawSubDevice(sd, dc.deviceId());
  if (!devfd) { return {}; }

  auto connection = std::make_shared<SubHidppConnection>(Token{}, dc.deviceId(), sd);
  if (dc.hasHidppSupport()) { connection->m_details.deviceFlags |= DeviceFlag::Hidpp; }

  auto* const conn = connection.get();
  connection->setupFileDescriptor(std::move(devfd),
                                  [conn](int fd) { conn->onHidppDataAvailable(fd); });
  connection->m_inputMapper = dc.inputMapper();

  connection->postTask([conn]() { conn->subDeviceInit(); });
  return connection;
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::sendVibrateCommand(uint8_t intensity, uint8_t length,
                                            RequestResultCallback cb)
{
  using namespace hidpp;

  if (const uint8_t pcIndex = m_featureSet.featureIndex(FeatureCode::PresenterControl); pcIndex != 0)
  {
    // Original Logitech Spotlight vibration protocol.
    length = std::min<uint8_t>(length, 10); // length should be between 0 to 10.

    Message vibrateMsg(Message::Type::Long, m_deviceIndex, pcIndex, 1, {length, 0xe8, intensity});
    sendRequest(std::move(vibrateMsg), std::move(cb));
    return;
  }

  const uint8_t hapticIndex = m_featureSet.featureIndex(FeatureCode::Haptic);
  if (hapticIndex == 0)
  {
    if (cb) { cb(MsgResult::FeatureNotSupported, Message()); }
    return;
  }

  // Spotlight 2 uses the newer HAPTIC feature. Its level is a global percentage
  // (setHapticLevel, function 2), and feedback is produced by asking the device
  // to play one of its built-in waveforms (playWaveform, function 4).
  //
  // "Completed" (0x07) is a concise notification waveform suitable for the
  // existing vibration timers. The legacy length has no HAPTIC equivalent.
  constexpr uint8_t completedWaveform = 0x07;
  constexpr uint8_t defaultDisabledLevel = 50;
  const bool enabled = intensity != 0;
  const uint8_t level = enabled ? hapticLevelFromIntensity(intensity) : defaultDisabledLevel;

  Message setLevelMsg(Message::Type::Long, m_deviceIndex, hapticIndex, 2,
                      {static_cast<uint8_t>(enabled), level});

  sendRequest(std::move(setLevelMsg), makeSafeCallback(
  [this, hapticIndex, cb = std::move(cb)](MsgResult result, Message&& response) mutable
  {
    if (result != MsgResult::Ok) {
      if (cb) { cb(result, std::move(response)); }
      return;
    }

    Message playMsg(Message::Type::Long, m_deviceIndex, hapticIndex, 4,
                    Message::Data{completedWaveform});
    sendRequest(std::move(playMsg), std::move(cb));
  }));
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::getBatteryLevelStatus(
  std::function<void(MsgResult, hidpp::BatteryInfo&&)> cb)
{
  using namespace hidpp;

  const auto batteryStatusIndex = m_featureSet.featureIndex(FeatureCode::BatteryStatus);
  const auto unifiedBatteryIndex = m_featureSet.featureIndex(FeatureCode::UnifiedBattery);
  const auto batteryIndex = batteryStatusIndex != 0 ? batteryStatusIndex : unifiedBatteryIndex;
  if (batteryIndex == 0)
  {
    if (cb) { cb(MsgResult::FeatureNotSupported, {}); }
    return;
  }

  // BATTERY_STATUS uses getBatteryLevelStatus (function 0), whereas
  // UNIFIED_BATTERY uses getStatus (function 1).
  const uint8_t function = batteryStatusIndex != 0 ? 0 : 1;
  Message batteryReqMsg(Message::Type::Short, m_deviceIndex, batteryIndex, function);
  sendRequest(std::move(batteryReqMsg),
  [cb = std::move(cb), unified = unifiedBatteryIndex != 0 && batteryStatusIndex == 0]
  (MsgResult res, Message&& msg) mutable
  {
    if (!cb) { return; }

    // UNIFIED_BATTERY returns the exact discharge percentage, an approximate
    // level, and the same status byte as BATTERY_STATUS. It has no "next
    // reported percentage", so use the current percentage for both fields.
    auto batteryInfo = (res != MsgResult::Ok)
      ? BatteryInfo{}
      : BatteryInfo{msg[4], unified ? msg[4] : msg[5], to_enum<BatteryStatus>(msg[6])};
    cb(res, std::move(batteryInfo));
  });
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::setPointerSpeed(uint8_t speed, RequestResultCallback cb)
{
  const uint8_t psIndex = m_featureSet.featureIndex(hidpp::FeatureCode::PointerSpeed);
  if (psIndex == 0x00)
  {
    if (cb) { cb(MsgResult::FeatureNotSupported, hidpp::Message()); }
    return;
  }

  speed = std::min<uint8_t>(speed, 0x09); // speed should be in range of 0-9
  // Pointer speed sent to the device with values 0x10 - 0x19
  // (The Qt version computed `0x10 & speed`, which always resulted in 0.)
  const auto pointerSpeed = static_cast<uint8_t>(0x10 | speed);

  sendRequest(hidpp::Message(hidpp::Message::Type::Long, m_deviceIndex, psIndex, 1,
                             hidpp::Message::Data{pointerSpeed}),
              std::move(cb));
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::setReceiverState(ReceiverState rs)
{
  if (rs == m_receiverState) { return; }

  log::debug(Category::Hid, "Receiver state ({}) changes from {} to {}", path(),
             toString(m_receiverState), toString(rs));
  m_receiverState = rs;
  receiverStateChanged.emit(m_receiverState);
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::setPresenterState(PresenterState ps)
{
  if (ps == m_presenterState) { return; }

  log::debug(Category::Hid, "Presenter state ({}) changes from {} to {}", path(),
             toString(m_presenterState), toString(ps));
  m_presenterState = ps;
  presenterStateChanged.emit(m_presenterState);
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::setBatteryInfo(const hidpp::BatteryInfo& bi)
{
  if (m_batteryInfo == bi) { return; }

  m_batteryInfo = bi;
  batteryInfoChanged.emit(m_batteryInfo);
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::initReceiver(std::function<void(ReceiverState)> cb)
{
  postSelf([this, cb = std::move(cb)]() mutable {
    if (m_receiverState == ReceiverState::Initializing
        || m_receiverState == ReceiverState::Initialized)
    {
      log::debug(Category::Hid, "Cannot init receiver when initializing or already initialized.");
      if (cb) { cb(m_receiverState); }
      return;
    }

    setReceiverState(ReceiverState::Initializing);

    if (busType() != BusType::Usb)
    {
      // If bus type is not USB return immediately with success result and initialized state
      setReceiverState(ReceiverState::Initialized);
      if (cb) { cb(m_receiverState); }
      return;
    }

    using namespace hidpp;
    using Type = hidpp::Message::Type;

    RequestBatch batch{{
      RequestBatchItem{
        // Reset device: get rid of any device configuration by other programs
        Message(Type::Short, DeviceIndex::DefaultDevice, Commands::GetRegister, 0, 0, {}),
        receiverInitStepLogger(0)
      },
      RequestBatchItem{
        // Turn off software bit and keep the wireless notification bit on
        Message(Type::Short, DeviceIndex::DefaultDevice, Commands::SetRegister, 0, 0,
                {0x00, 0x01, 0x00}),
        receiverInitStepLogger(1)
      },
      RequestBatchItem{
        // Initialize USB dongle
        Message(Type::Short, DeviceIndex::DefaultDevice, Commands::GetRegister, 0, 2, {}),
        receiverInitStepLogger(2)
      },
      RequestBatchItem{
        // ---
        Message(Type::Short, DeviceIndex::DefaultDevice, Commands::SetRegister, 0, 2,
                {0x02, 0x00, 0x00}),
        receiverInitStepLogger(3)
      },
      RequestBatchItem{
        // Now enable both software and wireless notification bit
        Message(Type::Short, DeviceIndex::DefaultDevice, Commands::SetRegister, 0, 0,
                {0x00, 0x09, 0x00}),
        receiverInitStepLogger(4)
      },
    }};

    sendRequestBatch(std::move(batch),
    makeSafeCallback([this, cb = std::move(cb)](std::vector<MsgResult>&& results)
    {
      setReceiverState(results.back() == MsgResult::Ok ? ReceiverState::Initialized
                                                       : ReceiverState::Error);
      if (cb) { cb(m_receiverState); }
    }, false));
  });
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::initPresenter(std::function<void(PresenterState)> cb)
{
  postSelf([this, cb = std::move(cb)]() mutable {
    if (m_presenterState == PresenterState::Initializing
        || m_presenterState == PresenterState::Initialized_Offline
        || m_presenterState == PresenterState::Initialized_Online)
    {
      log::debug(Category::Hid,
                 "Cannot init presenter when offline, initializing or already initialized.");
      if (cb) { cb(m_presenterState); }
      return;
    }

    setPresenterState(PresenterState::Initializing);

    m_featureSet.initFromDevice(deviceId(), makeSafeCallback(
    [this, cb = std::move(cb)](hidpp::FeatureSet::State state) mutable
    {
      using FState = hidpp::FeatureSet::State;
      switch (state)
      {
        case FState::Error: {
          setPresenterState(PresenterState::Error);
          break;
        }
        case FState::Uninitialized:
        case FState::Initializing: {
          log::error(Category::Hid, "Unexpected state from feature set.");
          setPresenterState(PresenterState::Error);
          break;
        }
        case FState::Initialized:
        {
          log::debug(Category::Hid, "Received {} supported features from device. ({})",
                     m_featureSet.featureCount(), path());

          registerForFeatureNotifications();
          updateDeviceFlags();
          initFeatures(makeSafeCallback(
          [this, cb = std::move(cb)](std::map<hidpp::FeatureCode, MsgResult>&& resultMap)
          {
            logInitFeatureResults(resultMap);
            featureSetInitialized.emit();
            setPresenterState(PresenterState::Initialized_Online);
            if (cb) { cb(m_presenterState); }
          }));
          return;
        }
      }
      if (cb) { cb(m_presenterState); }
    }));
  });
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::initFeatures(
  std::function<void(std::map<hidpp::FeatureCode, MsgResult>&&)> cb)
{
  using namespace hidpp;
  using ResultMap = std::map<FeatureCode, MsgResult>;

  RequestBatch batch;
  auto resultMap = std::make_shared<ResultMap>();

  const auto recordResult = [resultMap](FeatureCode fc) {
    return [resultMap, fc](MsgResult res, Message&& /* msg */) { resultMap->emplace(fc, res); };
  };

  // Reset spotlight device, if supported
  if (const auto resetFeatureIndex = m_featureSet.featureIndex(FeatureCode::Reset))
  {
    batch.emplace(RequestBatchItem{
      Message(Message::Type::Long, m_deviceIndex, resetFeatureIndex, 1),
      recordResult(FeatureCode::Reset)
    });
  }

  // Enable Next and back button on hold functionality.
  if (const auto contrFeatureIndex = m_featureSet.featureIndex(FeatureCode::ReprogramControlsV4))
  {
    if (hasFlags(DeviceFlags::NextHold))
    {
      batch.emplace(RequestBatchItem{
        Message(Message::Type::Long, m_deviceIndex, contrFeatureIndex, 3,
                Message::Data{0x00, 0xda, 0x33}),
        recordResult(FeatureCode::ReprogramControlsV4)
      });
    }

    if (hasFlags(DeviceFlags::BackHold))
    {
      batch.emplace(RequestBatchItem{
        Message(Message::Type::Long, m_deviceIndex, contrFeatureIndex, 3,
                Message::Data{0x00, 0xdc, 0x33}),
        recordResult(FeatureCode::ReprogramControlsV4)
      });
    }
  }

  if (const auto psFeatureIndex = m_featureSet.featureIndex(FeatureCode::PointerSpeed))
  {
    // Reset pointer speed to 0x14 - the device accepts values from 0x10 to 0x19
    batch.emplace(RequestBatchItem{
      Message(Message::Type::Long, m_deviceIndex, psFeatureIndex, 1, Message::Data{0x14}),
      recordResult(FeatureCode::PointerSpeed)
    });
  }

  sendRequestBatch(std::move(batch),
  [resultMap, cb = std::move(cb)](std::vector<MsgResult>&& /* results */) mutable {
    if (cb) { cb(std::move(*resultMap)); }
  });
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::updateDeviceFlags()
{
  DeviceFlags featureFlagsSet = DeviceFlag::NoFlags;
  DeviceFlags featureFlagsUnset = DeviceFlag::NoFlags;

  const auto logSupport = [this](hidpp::FeatureCode fc) {
    log::debug(Category::Hid, "Subdevice '{}' reported {} support.", path(), toString(fc));
  };

  const bool hasPresenterControl =
    m_featureSet.featureCodeSupported(hidpp::FeatureCode::PresenterControl);
  const bool hasHaptic = m_featureSet.featureCodeSupported(hidpp::FeatureCode::Haptic);
  if (hasPresenterControl || hasHaptic) {
    featureFlagsSet |= DeviceFlag::Vibrate;
    logSupport(hasPresenterControl ? hidpp::FeatureCode::PresenterControl
                                   : hidpp::FeatureCode::Haptic);
  } else {
    featureFlagsUnset |= DeviceFlag::Vibrate;
  }

  const bool hasBatteryStatus = m_featureSet.featureCodeSupported(hidpp::FeatureCode::BatteryStatus);
  const bool hasUnifiedBattery =
    m_featureSet.featureCodeSupported(hidpp::FeatureCode::UnifiedBattery);
  if (hasBatteryStatus || hasUnifiedBattery) {
    featureFlagsSet |= DeviceFlag::ReportBattery;
    logSupport(hasBatteryStatus ? hidpp::FeatureCode::BatteryStatus
                                : hidpp::FeatureCode::UnifiedBattery);
  } else {
    featureFlagsUnset |= DeviceFlag::ReportBattery;
  }

  InputMapper::SpecialMoveInputs specialMoveInputs;
  if (m_featureSet.featureCodeSupported(hidpp::FeatureCode::ReprogramControlsV4)) {
    featureFlagsSet |= DeviceFlags::NextHold;
    featureFlagsSet |= DeviceFlags::BackHold;
    specialMoveInputs.emplace_back(SpecialKeys::eventSequenceInfo(SpecialKeys::Key::NextHoldMove));
    specialMoveInputs.emplace_back(SpecialKeys::eventSequenceInfo(SpecialKeys::Key::BackHoldMove));
    logSupport(hidpp::FeatureCode::ReprogramControlsV4);
  }
  else {
    featureFlagsUnset |= DeviceFlags::NextHold;
    featureFlagsUnset |= DeviceFlags::BackHold;
  }
  if (m_inputMapper) { m_inputMapper->setSpecialMoveInputs(std::move(specialMoveInputs)); }

  if (m_featureSet.featureCodeSupported(hidpp::FeatureCode::PointerSpeed)) {
    featureFlagsSet |= DeviceFlags::PointerSpeed;
    logSupport(hidpp::FeatureCode::PointerSpeed);
  }
  else {
    // (The Qt version cleared BackHold here by mistake.)
    featureFlagsUnset |= DeviceFlags::PointerSpeed;
  }

  setFlags(featureFlagsUnset, false);
  setFlags(featureFlagsSet, true);
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::registerForFeatureNotifications()
{
  using namespace hidpp;

  // Logitech button next and back press and hold + movement
  if (const auto rcIndex = m_featureSet.featureIndex(FeatureCode::ReprogramControlsV4))
  {
    registerNotificationCallback(this, rcIndex, makeSafeCallback([](const Message& msg)
    {
      // Logitech Spotlight:
      //   * Next Button = 0xda
      //   * Back Button = 0xdc
      // Byte 5 and 7 indicate pressed buttons
      // Back and next can be pressed at the same time

      constexpr uint8_t ButtonNext = 0xda;
      constexpr uint8_t ButtonBack = 0xdc;
      const auto isNextPressed = msg[5] == ButtonNext || msg[7] == ButtonNext;
      const auto isBackPressed = msg[5] == ButtonBack || msg[7] == ButtonBack;
      log::debug(Category::Hid, "Buttons pressed: Next = {}, Back = {}", isNextPressed,
                 isBackPressed);
    }), 0 /* function 0 */);

    // Handling of move events by button hold is done in spotlight.cc
    //   byte 4 : -1 for left movement, 0 for right movement
    //   byte 5 : horizontal movement speed -128 to 127
    //   byte 6 : -1 for up movement, 0 for down movement
    //   byte 7 : vertical movement speed -128 to 127
  }

  if (const auto batIndex = m_featureSet.featureIndex(FeatureCode::BatteryStatus))
  {
    // A device can send a battery status spontaneously to the software.
    registerNotificationCallback(this, batIndex, makeSafeCallback([this](const Message& msg) {
      setBatteryInfo(BatteryInfo{msg[4], msg[5], to_enum<BatteryStatus>(msg[6])});
    }), 0 /* function 0 */);
  }

  if (const auto batIndex = m_featureSet.featureIndex(FeatureCode::UnifiedBattery))
  {
    registerNotificationCallback(this, batIndex, makeSafeCallback([this](const Message& msg) {
      setBatteryInfo(BatteryInfo{msg[4], msg[4], to_enum<BatteryStatus>(msg[6])});
    }), 0 /* function 0 */);
  }
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::registerForUsbNotifications()
{
  // Register for device connection notifications from the usb receiver
  registerNotificationCallback(this, hidpp::Notification::DeviceConnection, makeSafeCallback(
  [this](const hidpp::Message& msg)
  {
    const auto notificationDeviceIndex = msg.deviceIndex();
    const auto deviceKind = msg[4] & 0x0f;
    const bool linkEstablished = (msg[4] & (1 << 6)) == 0;
    log::debug(Category::Hid, "{}, device index = {}, device kind = {}, link established = {}",
               toString(hidpp::Notification::DeviceConnection), notificationDeviceIndex,
               deviceKind, linkEstablished);

    if (!m_deviceIndexKnown && deviceKind == 0x04)
    {
      m_deviceIndex = notificationDeviceIndex;
      m_deviceIndexKnown = true;
      log::info(Category::Hid, "Found presenter in Bolt receiver slot {}.", m_deviceIndex);
    }

    // A Bolt receiver can carry several devices. Ignore notifications that do
    // not belong to the presenter selected above.
    if (!m_deviceIndexKnown || notificationDeviceIndex != m_deviceIndex) {
      return;
    }

    if (!linkEstablished) {
      if (m_presenterState == PresenterState::Initialized_Online) {
        setPresenterState(PresenterState::Initialized_Offline);
      }
      log::info(Category::Hid, "HID++ device '{}' went offline.", path());
      return;
    }

    if (m_presenterState == PresenterState::Uninitialized_Offline
        || m_presenterState == PresenterState::Initialized_Offline
        || m_presenterState == PresenterState::Uninitialized
        || m_presenterState == PresenterState::Error)
    {
      log::info(Category::Hid, "HID++ device '{}' came online.", path());
      checkAndUpdatePresenterState(makeSafeCallback([](PresenterState /* ps */) {}));
    }
  }));
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::subDeviceInit()
{
  if (!hasFlags(DeviceFlag::Hidpp)) { return; }

  registerForUsbNotifications();

  // Init receiver - will return almost immediately for bluetooth connections
  initReceiver(makeSafeCallback([this](ReceiverState /* rs */)
  {
    // Independent of the receiver init result, find the presenter slot and
    // initialize the device HID++ features.
    findPresenterDeviceIndex(hidpp::DeviceIndex::WirelessDevice1,
    makeSafeCallback([this](bool /* found */) {
      checkAndUpdatePresenterState(makeSafeCallback([](PresenterState /* ps */) {}));
    }));
  }));
}

// -------------------------------------------------------------------------------------------------
SubHidppConnection::ReceiverState SubHidppConnection::receiverState() const {
  return m_receiverState;
}

// -------------------------------------------------------------------------------------------------
SubHidppConnection::PresenterState SubHidppConnection::presenterState() const {
  return m_presenterState;
}

// -------------------------------------------------------------------------------------------------
hidpp::ProtocolVersion SubHidppConnection::protocolVersion() const {
  return m_protocolVersion;
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::triggerBatteryInfoUpdate()
{
  getBatteryLevelStatus(makeSafeCallback([this](MsgResult res, hidpp::BatteryInfo&& bi)
  {
    if (res != MsgResult::Ok) {
      return;
    }
    setBatteryInfo(bi);
  }));
}

// -------------------------------------------------------------------------------------------------
const hidpp::BatteryInfo& SubHidppConnection::batteryInfo() const {
  return m_batteryInfo;
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::sendPing(RequestResultCallback cb)
{
  sendPing(m_deviceIndex, std::move(cb));
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::sendPing(uint8_t deviceIndex, RequestResultCallback cb)
{
  using namespace hidpp;
  // A HID++ root ping also returns the device protocol version.
  Message pingMsg(Message::Type::Short, deviceIndex, 0, 1, getRandomPingPayload());
  sendRequest(std::move(pingMsg), std::move(cb));
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::findPresenterDeviceIndex(uint8_t candidate, std::function<void(bool)> cb)
{
  if (m_deviceIndexKnown)
  {
    if (cb) { cb(true); }
    return;
  }

  if (candidate > hidpp::DeviceIndex::WirelessDevice6)
  {
    if (cb) { cb(false); }
    return;
  }

  sendPing(candidate, makeSafeCallback(
  [this, candidate, cb = std::move(cb)](MsgResult result, hidpp::Message&& /* msg */) mutable
  {
    if (result == MsgResult::Ok)
    {
      m_deviceIndex = candidate;
      m_deviceIndexKnown = true;
      log::info(Category::Hid, "Found HID++ device in Bolt receiver slot {}.", m_deviceIndex);
      if (cb) { cb(true); }
      return;
    }

    findPresenterDeviceIndex(static_cast<uint8_t>(candidate + 1), std::move(cb));
  }));
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::getProtocolVersion(
  std::function<void(MsgResult, hidpp::Error, hidpp::ProtocolVersion)> cb)
{
  sendPing([cb = std::move(cb)](MsgResult res, hidpp::Message&& msg) {
    if (!cb) { return; }
    const auto pv = (res == MsgResult::Ok) ? hidpp::ProtocolVersion{msg[4], msg[5]}
                                           : hidpp::ProtocolVersion();
    log::debug(Category::Hid, "getProtocolVersion() => {}, version = {}.{}", toString(res),
               pv.major, pv.minor);
    cb(res, (res == MsgResult::HidppError) ? msg.errorCode() : hidpp::Error::NoError, pv);
  });
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::checkPresenterOnline(std::function<void(bool, hidpp::ProtocolVersion)> cb)
{
  getProtocolVersion(
  [cb = std::move(cb)](MsgResult res, hidpp::Error err, hidpp::ProtocolVersion pv) {
    if (!cb) { return; }
    const bool deviceOnline = MsgResult::Ok == res && err == hidpp::Error::NoError;
    if (!deviceOnline && err != hidpp::Error::Unsupported) {
      // Unsupported is send as error if the device is offline
      log::warning(Category::Hid, "Unexpected error for offline device ({}, {})", toString(res),
                   toString(err));
    }
    cb(deviceOnline, pv);
  });
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::checkAndUpdatePresenterState(std::function<void(PresenterState)> cb)
{
  postSelf([this, cb = std::move(cb)]() mutable
  {
    if (m_presenterState == PresenterState::Initializing)
    {
      if (cb) { cb(m_presenterState); }
      return;
    }

    checkPresenterOnline(makeSafeCallback(
    [this, cb = std::move(cb)](bool isOnline, hidpp::ProtocolVersion pv) mutable
    {
      if (!isOnline)
      {
        switch (m_presenterState)
        {
          case PresenterState::Initialized_Online:
          case PresenterState::Initialized_Offline: {
            setPresenterState(PresenterState::Initialized_Offline);
            break;
          }
          case PresenterState::Error:
          case PresenterState::Initializing: break;
          case PresenterState::Uninitialized_Offline:
          case PresenterState::Uninitialized: {
            setPresenterState(PresenterState::Uninitialized_Offline);
          }
        }
        if (cb) { cb(m_presenterState); }
        return;
      }

      // device is online, set protocol version and init device feature table if necessary.
      m_protocolVersion = pv;

      if (m_presenterState == PresenterState::Uninitialized
          || m_presenterState == PresenterState::Uninitialized_Offline
          || m_presenterState == PresenterState::Error)
      {
        if (m_protocolVersion.smallerThan(2, 0))
        {
          log::warning(Category::Hid, "Hid++ version < 2.0 not supported. ({})", path());
          setPresenterState(PresenterState::Error);
          if (cb) { cb(m_presenterState); }
          return;
        }

        initPresenter(std::move(cb));
      }
      else if (m_presenterState == PresenterState::Initialized_Offline)
      {
        initFeatures(makeSafeCallback(
        [this, cb = std::move(cb)](std::map<hidpp::FeatureCode, MsgResult>&& resultMap)
        {
          logInitFeatureResults(resultMap);
          setPresenterState(PresenterState::Initialized_Online);
          if (cb) { cb(m_presenterState); }
        }));
      }
      else if (m_presenterState == PresenterState::Initialized_Online)
      {
        if (cb) { cb(m_presenterState); }
      }
    }));
  });
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::onHidppDataAvailable(int fd)
{
  hidpp::Message msg(std::vector<uint8_t>(hidpp::Message::LONG_MSG_SIZE));
  const auto res = ::read(fd, msg.data(), msg.dataSize());
  if (res < 0) {
    if (errno != EAGAIN) {
      socketReadError.emit(errno);
    }
    return;
  }

  if (!msg.isValid())
  {
    if (msg[0] != 0x02) { // just ignore regular HID reports from the Logitech Spotlight
      log::debug(Category::Hid, "Received invalid HID++ message '{}' from {}", msg.hex(), path());
    }
    return;
  }

  if (msg.isError()) {
    // Find first matching request for the incoming error reply
    const auto it = std::ranges::find_if(m_requests, [&msg](const RequestEntry& requestEntry) {
      return msg.isErrorResponseTo(requestEntry.request);
    });

    if (it != m_requests.end())
    {
      log::debug(Category::Hid, "Received hidpp error with code = {} on {} ({})",
                 to_integral(msg.errorCode()), path(), msg.hex());
      auto callBack = std::move(it->callBack);
      m_requests.erase(it);
      if (callBack) { callBack(MsgResult::HidppError, std::move(msg)); }
    }
    else {
      log::warning(Category::Hid, "Received error hidpp message '{}' without matching request.",
                   msg.hex());
    }
    return;
  }

  // Find first matching request for the incoming reply
  const auto it = std::ranges::find_if(m_requests, [&msg](const RequestEntry& requestEntry) {
    return msg.isResponseTo(requestEntry.request);
  });

  if (it != m_requests.end())
  {
    // Found matching request
    log::debug(Category::Hid, "Received {} bytes on {} ({})", msg.size(), path(), msg.hex());
    auto callBack = std::move(it->callBack);
    m_requests.erase(it);
    if (callBack) { callBack(MsgResult::Ok, std::move(msg)); }
  }
  else if (msg.softwareId() == 0 || msg.subId() < 0x80)
  {
    // Event/Notification: notify subscribers
    for (const auto& subscriber : m_notificationSubscribers[msg.featureIndex()]) {
      if (subscriber.function > 15 || subscriber.function == msg.function()) {
        subscriber.cb(msg);
      }
    }
  }
  else
  {
    log::warning(Category::Hid, "Received hidpp message '{}' without matching request.", msg.hex());
  }
}

// -------------------------------------------------------------------------------------------------
void SubHidppConnection::clearTimedOutRequests()
{
  const auto now = std::chrono::steady_clock::now();

  // Collect timed out requests first, callbacks might send new requests.
  std::list<RequestEntry> timedOut;
  for (auto it = m_requests.begin(); it != m_requests.end();) {
    if (now > it->validUntil) {
      auto next = std::next(it);
      timedOut.splice(timedOut.end(), m_requests, it);
      it = next;
    } else {
      ++it;
    }
  }

  if (m_requests.empty()) {
    m_requestCleanupTimer.stop();
  }

  for (auto& entry : timedOut) {
    if (entry.callBack) { entry.callBack(MsgResult::Timeout, hidpp::Message()); }
  }
}

} // namespace projecteur
