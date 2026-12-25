// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
#pragma once

#include "device.h"
#include "hidpp.h"
#include "timer.h"

#include <chrono>
#include <list>
#include <map>
#include <unordered_map>

namespace projecteur {

// -------------------------------------------------------------------------------------------------
/// Hid++ connection class
class SubHidppConnection : public SubHidrawConnection, public HidppConnectionInterface
{
public:
  /// Initialization state of the Usb dongle - for bluetooth this will be always initialized.
  enum class ReceiverState : uint8_t { Uninitialized, Initializing, Initialized, Error };
  /// Initialization state of the wireless presenter.
  /// * Uninitialized - no information had been collected and no defaults had been set up
  /// * Uninitialized_Offline - same as above, but online check detected offline device
  /// * Initializing  - currently fetching feature sets and setting defaults and other information
  /// * Initialized_Online  - device initialized and online
  /// * Initialized_Offline - device initialized but offline (only relevant when using usb dongle)
  /// * Error - An error occured during initialization.
  enum class PresenterState : uint8_t { Uninitialized, Uninitialized_Offline, Initializing,
                                        Initialized_Online, Initialized_Offline, Error };

  [[nodiscard]] static std::shared_ptr<SubHidppConnection> create(const DeviceScan::SubDevice& sd,
                                                                  const DeviceConnection& dc);

  SubHidppConnection(SubHidrawConnection::Token, const DeviceId&, const DeviceScan::SubDevice&);
  ~SubHidppConnection() override;

  using SubHidrawConnection::sendData;

  // --- HidppConnectionInterface implementation:

  [[nodiscard]] BusType busType() const override { return m_details.deviceId.busType; }
  [[nodiscard]] uint8_t deviceIndex() const override { return m_deviceIndex; }
  ssize_t sendData(std::vector<uint8_t> msg) override;
  ssize_t sendData(hidpp::Message msg) override;
  void sendData(std::vector<uint8_t> msg, SendResultCallback resultCb) override;
  void sendData(hidpp::Message msg, SendResultCallback resultCb) override;
  void sendDataBatch(DataBatch dataBatch, DataBatchResultCallback cb,
                     bool continueOnError = false) override;
  void sendRequest(std::vector<uint8_t> data, RequestResultCallback responseCb) override;
  void sendRequest(hidpp::Message msg, RequestResultCallback responseCb) override;
  void sendRequestBatch(RequestBatch requestBatch, RequestBatchResultCallback cb,
                        bool continueOnError = false) override;

  void registerNotificationCallback(const void* owner, hidpp::Notification notification,
                                    NotificationCallback cb, uint8_t function = 0xff) override;
  void registerNotificationCallback(const void* owner, uint8_t featureIndex,
                                    NotificationCallback cb, uint8_t function = 0xff) override;
  void unregisterNotificationCallback(const void* owner, uint8_t featureIndex,
                                      uint8_t function = 0xff) override;
  void unregisterNotificationCallback(const void* owner, hidpp::Notification notification,
                                      uint8_t function = 0xff) override;

  // ---

  [[nodiscard]] PresenterState presenterState() const;
  [[nodiscard]] ReceiverState receiverState() const;
  [[nodiscard]] const hidpp::FeatureSet& featureSet() const { return m_featureSet; }

  [[nodiscard]] hidpp::ProtocolVersion protocolVersion() const;
  /// Request the current battery state; batteryInfoChanged is emitted on changes.
  void triggerBatteryInfoUpdate();
  [[nodiscard]] const hidpp::BatteryInfo& batteryInfo() const;

  void sendPing(RequestResultCallback cb);
  void sendVibrateCommand(uint8_t intensity, uint8_t length, RequestResultCallback cb);
  /// Set device pointer speed - speed needs to be in the range [0-9]
  void setPointerSpeed(uint8_t speed, RequestResultCallback cb);

  // --- signals
  sigc::signal<void(ReceiverState)> receiverStateChanged;
  sigc::signal<void(PresenterState)> presenterStateChanged;
  sigc::signal<void()> featureSetInitialized;
  sigc::signal<void(const hidpp::BatteryInfo&)> batteryInfoChanged;

private:
  void subDeviceInit();
  void initReceiver(std::function<void(ReceiverState)>);
  void initPresenter(std::function<void(PresenterState)>);
  void updateDeviceFlags();
  void registerForUsbNotifications();
  void registerForFeatureNotifications();
  /// Initializes features. Returns a map of initalized features and the result from it.
  void initFeatures(std::function<void(std::map<hidpp::FeatureCode, MsgResult>&&)> cb);

  void getBatteryLevelStatus(std::function<void(MsgResult, hidpp::BatteryInfo&&)> cb);

  void setReceiverState(ReceiverState rs);
  void setPresenterState(PresenterState ps);
  void setBatteryInfo(const hidpp::BatteryInfo& bi);

  void onHidppDataAvailable(int fd);

  void getProtocolVersion(std::function<void(MsgResult, hidpp::Error, hidpp::ProtocolVersion)> cb);
  void checkPresenterOnline(std::function<void(bool, hidpp::ProtocolVersion)> cb);
  void checkAndUpdatePresenterState(std::function<void(PresenterState)> cb);

  void clearTimedOutRequests();
  void findPresenterDeviceIndex(uint8_t candidate, std::function<void(bool)> cb);
  void sendPing(uint8_t deviceIndex, RequestResultCallback cb);

  void sendDataBatch(DataBatch dataBatch, DataBatchResultCallback cb, bool continueOnError,
                     std::vector<MsgResult> results);
  void sendRequestBatch(RequestBatch requestBatch, RequestBatchResultCallback cb,
                        bool continueOnError, std::vector<MsgResult> results);

  hidpp::FeatureSet m_featureSet;
  hidpp::ProtocolVersion m_protocolVersion;
  hidpp::BatteryInfo m_batteryInfo;
  uint8_t m_deviceIndex = hidpp::DeviceIndex::WirelessDevice1;
  bool m_deviceIndexKnown = true;

  ReceiverState m_receiverState = ReceiverState::Uninitialized;
  PresenterState m_presenterState = PresenterState::Uninitialized;

  /// A request entry for request messages sent to the device.
  struct RequestEntry {
    hidpp::Message request;
    std::chrono::time_point<std::chrono::steady_clock> validUntil;
    RequestResultCallback callBack;
  };

  std::list<RequestEntry> m_requests;
  Timer m_requestCleanupTimer;

  struct Subscriber { const void* owner = nullptr; uint8_t function; NotificationCallback cb; };
  std::unordered_map<uint8_t, std::list<Subscriber>> m_notificationSubscribers;
};

[[nodiscard]] const char* toString(SubHidppConnection::ReceiverState rs, bool withClass = true);
[[nodiscard]] const char* toString(SubHidppConnection::PresenterState ps, bool withClass = true);

} // namespace projecteur
