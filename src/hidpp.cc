// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md

#include "hidpp.h"

#include "enum-helper.h"
#include "log.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <format>
#include <iterator>
#include <memory>
#include <random>
#include <ranges>

#include <glibmm/keyfile.h>
#include <glibmm/miscutils.h>

namespace projecteur {
namespace {
  using log::Category;

  // -----------------------------------------------------------------------------------------------
  constexpr int featureSetCacheFormatVersion = 1;

  // -----------------------------------------------------------------------------------------------
  namespace Defaults {
    constexpr uint8_t HidppSoftwareId = 7;
  } // end namespace Defaults

  // -----------------------------------------------------------------------------------------------
  // -- HID++ message offsets
  namespace Offset {
    constexpr uint32_t Type = 0;
    constexpr uint32_t DeviceIndex = 1;
    constexpr uint32_t SubId = 2;
    constexpr uint32_t FeatureIndex = SubId;
    constexpr uint32_t Address = 3;

    constexpr uint32_t ErrorSubId = 3;
    constexpr uint32_t ErrorFeatureIndex = ErrorSubId;
    constexpr uint32_t ErrorAddress = 4;
    constexpr uint32_t ErrorCode = 5;

    constexpr uint32_t Payload = 4;

    constexpr uint32_t FwType = Payload;
    constexpr uint32_t FwPrefix = FwType + 1;
    constexpr uint32_t FwVersion = FwPrefix + 3;
    constexpr uint32_t FwBuild = FwVersion + 2;
  } // end namespace Offset

  // -----------------------------------------------------------------------------------------------
  namespace Defines {
    constexpr uint8_t ErrorShort = 0x8f;
    constexpr uint8_t ErrorLong = 0xff;
  } // end namespace Defines

  // -----------------------------------------------------------------------------------------------
  constexpr uint8_t funcSwIdToByte(uint8_t function, uint8_t swId) {
    return static_cast<uint8_t>((swId & 0x0f) | ((function & 0x0f) << 4));
  }

  // -----------------------------------------------------------------------------------------------
  uint8_t getRandomByte()
  {
    static std::mt19937 gen(std::random_device{}());
    std::uniform_int_distribution<unsigned> distribution(0, 0xff);
    return static_cast<uint8_t>(distribution(gen));
  }

  // -----------------------------------------------------------------------------------------------
  std::string toHex(std::span<const uint8_t> bytes)
  {
    std::string result;
    result.reserve(bytes.size() * 2);
    for (const auto b : bytes) { std::format_to(std::back_inserter(result), "{:02x}", b); }
    return result;
  }

  // -----------------------------------------------------------------------------------------------
  // HID++ feature set cache: a key file in $XDG_CACHE_HOME/projecteur/, avoids querying the
  // (slow, wireless) device for its feature table on every connect.
  std::string featureSetCacheFile()
  {
    return Glib::build_filename(Glib::get_user_cache_dir(), "projecteur", "hidpp-features.ini");
  }

  std::string featureSetCacheGroup(const DeviceId& dId) {
    return std::format("Device_{}_{}", formatHexId(dId.vendorId), formatHexId(dId.productId));
  }

  // -----------------------------------------------------------------------------------------------
  bool loadCachedFeatureSet(const DeviceId& dId, const hidpp::FirmwareInfo& firmware,
                            hidpp::FeatureSet::FeatureTable& featureTable)
  {
    try {
      auto keyFile = Glib::KeyFile::create();
      keyFile->load_from_file(featureSetCacheFile());
      const auto group = featureSetCacheGroup(dId);

      if (keyFile->get_integer(group, "format") != featureSetCacheFormatVersion) { return false; }
      if (keyFile->get_string(group, "firmware") != toHex(firmware.msg().rawData())) { return false; }

      hidpp::FeatureSet::FeatureTable cachedTable;
      for (const auto& entry : keyFile->get_string_list(group, "features")) {
        // entry format: "cccc:ii" (feature code : feature index, hex)
        const std::string_view sv = entry.raw();
        const auto colon = sv.find(':');
        if (colon == std::string_view::npos) { return false; }
        uint16_t code = 0;
        uint8_t index = 0;
        if (std::from_chars(sv.data(), sv.data() + colon, code, 16).ec != std::errc()
            || std::from_chars(sv.data() + colon + 1, sv.data() + sv.size(), index, 16).ec
                 != std::errc()) {
          return false;
        }
        cachedTable.emplace(code, index);
      }
      featureTable = std::move(cachedTable);
      return true;
    }
    catch (const Glib::Error&) {
      return false; // no cache yet, or not cached for this device
    }
  }

  // -----------------------------------------------------------------------------------------------
  void cacheFeatureSet(const DeviceId& dId, const hidpp::FirmwareInfo& firmware,
                       const hidpp::FeatureSet::FeatureTable& featureTable)
  {
    const auto file = featureSetCacheFile();
    auto keyFile = Glib::KeyFile::create();
    try {
      keyFile->load_from_file(file, Glib::KeyFile::Flags::KEEP_COMMENTS);
    }
    catch (const Glib::Error&) {
      // start a new cache file
    }

    const auto group = featureSetCacheGroup(dId);
    std::vector<Glib::ustring> features;
    features.reserve(featureTable.size());
    for (const auto& [code, index] : featureTable) {
      features.emplace_back(std::format("{:04x}:{:02x}", code, index));
    }
    keyFile->set_integer(group, "format", featureSetCacheFormatVersion);
    keyFile->set_string(group, "firmware", toHex(firmware.msg().rawData()));
    keyFile->set_string_list(group, "features", features);

    try {
      std::error_code ec;
      std::filesystem::create_directories(std::filesystem::path(file).parent_path(), ec);
      keyFile->save_to_file(file);
    }
    catch (const Glib::Error& e) {
      log::debug(Category::Hid, "Could not write HID++ feature cache '{}': {}", file, e.what());
    }
  }
}  // end anonymous namespace

// -------------------------------------------------------------------------------------------------
const char* toString(HidppConnectionInterface::MsgResult res)
{
  using MsgResult = HidppConnectionInterface::MsgResult;
  switch (res) {
    ENUM_CASE_STRINGIFY(MsgResult::Ok);
    ENUM_CASE_STRINGIFY(MsgResult::InvalidFormat);
    ENUM_CASE_STRINGIFY(MsgResult::WriteError);
    ENUM_CASE_STRINGIFY(MsgResult::Timeout);
    ENUM_CASE_STRINGIFY(MsgResult::HidppError);
    ENUM_CASE_STRINGIFY(MsgResult::FeatureNotSupported);
  }
  return "MsgResult::(unknown)";
}

namespace hidpp {
// -------------------------------------------------------------------------------------------------
const char* toString(Error e)
{
  switch (e) {
    ENUM_CASE_STRINGIFY(Error::NoError);
    ENUM_CASE_STRINGIFY(Error::Unknown);
    ENUM_CASE_STRINGIFY(Error::InvalidArgument);
    ENUM_CASE_STRINGIFY(Error::OutOfRange);
    ENUM_CASE_STRINGIFY(Error::HWError);
    ENUM_CASE_STRINGIFY(Error::LogitechInternal);
    ENUM_CASE_STRINGIFY(Error::InvalidFeatureIndex);
    ENUM_CASE_STRINGIFY(Error::InvalidFunctionId);
    ENUM_CASE_STRINGIFY(Error::Busy);
    ENUM_CASE_STRINGIFY(Error::Unsupported);
  }
  return "Error::(unknown)";
}

// -------------------------------------------------------------------------------------------------
Message::Data getRandomPingPayload() {
  return {0, 0, getRandomByte()};
}

// -------------------------------------------------------------------------------------------------
Message::Message() = default;

// -------------------------------------------------------------------------------------------------
Message::Message(Type type)
  : Message(type, DeviceIndex::DefaultDevice, 0, 0, Defaults::HidppSoftwareId, {})
{}

// -------------------------------------------------------------------------------------------------
Message::Message(std::vector<uint8_t>&& data) : m_data(std::move(data)) {}

// -------------------------------------------------------------------------------------------------
Message::Message(Type type, uint8_t deviceIndex, uint8_t featureIndex, uint8_t function,
                 uint8_t swId, Data payload)
  : Message(Data{to_integral(type), deviceIndex, featureIndex, funcSwIdToByte(function, swId)})
{
  if (type == Type::Invalid) { return; }

  m_data.reserve(m_data.size() + payload.size());
  std::ranges::move(payload, std::back_inserter(m_data));

  if (type == Type::Long) { m_data.resize(LONG_MSG_SIZE, 0x0); }
  else if (type == Type::Short) { m_data.resize(SHORT_MSG_SIZE, 0x0); }
}

// -------------------------------------------------------------------------------------------------
Message::Message(Type type, uint8_t deviceIndex, uint8_t featureIndex, uint8_t function,
                 Data payload)
  : Message(type, deviceIndex, featureIndex, function, Defaults::HidppSoftwareId, std::move(payload))
{}

// -------------------------------------------------------------------------------------------------
Message::Message(Type type, uint8_t deviceIndex, uint8_t featureIndex, Data payload)
  : Message(type, deviceIndex, featureIndex, 0, Defaults::HidppSoftwareId, std::move(payload))
{}

// -------------------------------------------------------------------------------------------------
Message::Message(Type type, uint8_t deviceIndex, Data payload)
  : Message(type, deviceIndex, 0, 0, Defaults::HidppSoftwareId, std::move(payload))
{}

// -------------------------------------------------------------------------------------------------
size_t Message::size() const
{
  if (isLong()) { return LONG_MSG_SIZE; }
  if (isShort()) { return SHORT_MSG_SIZE; }
  return 0;
}

// -------------------------------------------------------------------------------------------------
Message::Type Message::type() const
{
  if (isLong()) { return Type::Long; }
  if (isShort()) { return Type::Short; }
  return Type::Invalid;
}

// -------------------------------------------------------------------------------------------------
bool Message::isValid() const { return isLong() || isShort(); }

// -------------------------------------------------------------------------------------------------
bool Message::isShort() const {
  return m_data.size() >= SHORT_MSG_SIZE && m_data[Offset::Type] == to_integral(Type::Short);
}

// -------------------------------------------------------------------------------------------------
bool Message::isLong() const {
  return m_data.size() >= LONG_MSG_SIZE && m_data[Offset::Type] == to_integral(Type::Long);
}

// -------------------------------------------------------------------------------------------------
bool Message::isError() const
{
  if (isShort() && m_data[Offset::SubId] == Defines::ErrorShort) { return true; }
  if (isLong() && m_data[Offset::SubId] == Defines::ErrorLong) { return true; }
  return false;
}

// -------------------------------------------------------------------------------------------------
uint8_t Message::errorSubId() const { return m_data[Offset::ErrorSubId]; }
uint8_t Message::errorAddress() const { return m_data[Offset::ErrorAddress]; }
uint8_t Message::errorFeatureIndex() const { return m_data[Offset::ErrorFeatureIndex]; }
uint8_t Message::errorFunction() const { return (m_data[Offset::ErrorAddress] & 0xf0) >> 4; }
uint8_t Message::errorSoftwareId() const { return m_data[Offset::ErrorAddress] & 0x0f; }
Error Message::errorCode() const { return to_enum<Error>(m_data[Offset::ErrorCode]); }

// -------------------------------------------------------------------------------------------------
uint8_t Message::deviceIndex() const { return m_data[Offset::DeviceIndex]; }
void Message::setDeviceIndex(uint8_t index) { m_data[Offset::DeviceIndex] = index; }
uint8_t Message::subId() const { return m_data[Offset::SubId]; }
uint8_t Message::address() const { return m_data[Offset::Address]; }
uint8_t Message::featureIndex() const { return m_data[Offset::FeatureIndex]; }
uint8_t Message::function() const { return (m_data[Offset::Address] & 0xf0) >> 4; }
uint8_t Message::softwareId() const { return m_data[Offset::Address] & 0x0f; }
void Message::setSubId(uint8_t subId) { m_data[Offset::SubId] = subId; }
void Message::setAddress(uint8_t address) { m_data[Offset::Address] = address; }
void Message::setFeatureIndex(uint8_t featureIndex) { m_data[Offset::FeatureIndex] = featureIndex; }

// -------------------------------------------------------------------------------------------------
void Message::setFunction(uint8_t function) {
  m_data[Offset::Address] =
    static_cast<uint8_t>(((function & 0x0f) << 4) | (m_data[Offset::Address] & 0x0f));
}

// -------------------------------------------------------------------------------------------------
void Message::setSoftwareId(uint8_t softwareId) {
  m_data[Offset::Address] =
    static_cast<uint8_t>((softwareId & 0x0f) | (m_data[Offset::Address] & 0xf0));
}

// -------------------------------------------------------------------------------------------------
bool Message::isResponseTo(const Message& other) const
{
  if (!isValid() || !other.isValid()) { return false; }

  return deviceIndex() == other.deviceIndex()
         && subId() == other.subId()
         && address() == other.address();
}

// -------------------------------------------------------------------------------------------------
bool Message::isErrorResponseTo(const Message& other) const
{
  if (!isValid() || !other.isValid()) { return false; }

  return deviceIndex() == other.deviceIndex()
         && errorSubId() == other.subId()
         && errorAddress() == other.address();
}

// -------------------------------------------------------------------------------------------------
Message& Message::convertToLong()
{
  if (!isShort()) { return *this; }

  // Resize data vector, pad with zeroes.
  m_data.resize(LONG_MSG_SIZE, 0);
  m_data[Offset::Type] = to_integral(Type::Long);
  return *this;
}

// -------------------------------------------------------------------------------------------------
Message Message::toLong() const {
  return Message(*this).convertToLong();
}

// -------------------------------------------------------------------------------------------------
std::string Message::hex() const
{
  return toHex(std::span(m_data).first(isValid() ? size() : m_data.size()));
}

// =================================================================================================
FeatureSet::FeatureSet(HidppConnectionInterface* connection)
  : m_connection(connection)
{}

// -------------------------------------------------------------------------------------------------
FeatureSet::State FeatureSet::state() const {
  return m_state;
}

// -------------------------------------------------------------------------------------------------
void FeatureSet::setState(State s)
{
  if (s == m_state) { return; }

  m_state = s;
  stateChanged.emit(m_state);
}

// -------------------------------------------------------------------------------------------------
void FeatureSet::getFeatureIndex(FeatureCode fc, std::function<void(MsgResult, uint8_t)> cb)
{
  postSelf([this, fc, cb = std::move(cb)]() mutable
  {
    if (m_connection == nullptr)
    {
      if (cb) { cb(MsgResult::WriteError, 0); }
      return;
    }

    const auto fcLSB = static_cast<uint8_t>(to_integral(fc) >> 8);
    const auto fcMSB = static_cast<uint8_t>(to_integral(fc) & 0x00ff);

    Message featureIndexReqMsg(Message::Type::Long, m_connection->deviceIndex(),
                               Message::Data{fcLSB, fcMSB});

    m_connection->sendRequest(std::move(featureIndexReqMsg),
    [cb = std::move(cb), fc](MsgResult result, Message&& msg)
    {
      const uint8_t index = (result != MsgResult::Ok) ? 0 : msg[4];
      log::debug(Category::Hid, "getFeatureIndex({}) => {}, {}", to_integral(fc), toString(result),
                 index);
      if (cb) { cb(result, index); }
    });
  });
}

// -------------------------------------------------------------------------------------------------
void FeatureSet::getFeatureCount(std::function<void(MsgResult, uint8_t, uint8_t)> cb)
{
  getFeatureIndex(FeatureCode::FeatureSet, makeSafeCallback(
  [this, cb = std::move(cb)](MsgResult res, uint8_t featureIndex) mutable
  {
    if (res != MsgResult::Ok)
    {
      if (cb) { cb(res, 0, 0); }
      return;
    }

    Message featureCountReqMsg(Message::Type::Long, m_connection->deviceIndex(), featureIndex);

    m_connection->sendRequest(std::move(featureCountReqMsg),
    [featureIndex, cb = std::move(cb)](MsgResult result, Message&& msg) {
      if (cb) { cb(result, featureIndex, (result != MsgResult::Ok) ? 0 : msg[4]); }
    });
  }));
}

// -------------------------------------------------------------------------------------------------
void FeatureSet::getFirmwareCount(std::function<void(MsgResult, uint8_t, uint8_t)> cb)
{
  getFeatureIndex(FeatureCode::FirmwareVersion, makeSafeCallback(
  [this, cb = std::move(cb)](MsgResult res, uint8_t featureIndex) mutable
  {
    if (res != MsgResult::Ok)
    {
      if (cb) { cb(res, 0, 0); }
      return;
    }

    Message fwCountReqMsg(Message::Type::Long, m_connection->deviceIndex(), featureIndex);

    m_connection->sendRequest(std::move(fwCountReqMsg),
    [featureIndex, cb = std::move(cb)](MsgResult result, Message&& msg)
    {
      const uint8_t count = (result != MsgResult::Ok) ? 0 : msg[4];
      log::debug(Category::Hid, "getFirmwareCount() => {}, featureIndex = {}, count = {}",
                 toString(result), featureIndex, count);
      if (cb) { cb(result, featureIndex, count); }
    });
  }));
}

// -------------------------------------------------------------------------------------------------
void FeatureSet::getFirmwareInfo(uint8_t fwIndex, uint8_t entity,
                                 std::function<void(MsgResult, FirmwareInfo&&)> cb)
{
  if (m_connection == nullptr)
  {
    if (cb) { cb(MsgResult::WriteError, FirmwareInfo()); }
    return;
  }

  Message fwVerReqMessage(Message::Type::Long, m_connection->deviceIndex(), fwIndex, 1,
                          Message::Data{entity});

  m_connection->sendRequest(std::move(fwVerReqMessage),
  [cb = std::move(cb)](MsgResult res, Message&& msg) {
    if (cb) { cb(res, FirmwareInfo(std::move(msg))); }
  });
}

// -------------------------------------------------------------------------------------------------
void FeatureSet::getMainFirmwareInfo(std::function<void(MsgResult, FirmwareInfo&&)> cb)
{
  getFirmwareCount(makeSafeCallback(
  [this, cb = std::move(cb)](MsgResult res, uint8_t featureIndex, uint8_t count) mutable
  {
    if (res != MsgResult::Ok)
    {
      if (cb) { cb(res, FirmwareInfo()); }
      return;
    }
    getMainFirmwareInfo(featureIndex, count, 0, std::move(cb));
  }));
}

// -------------------------------------------------------------------------------------------------
void FeatureSet::getMainFirmwareInfo(uint8_t fwIndex, uint8_t max, uint8_t current,
                                     std::function<void(MsgResult, FirmwareInfo&&)> cb)
{
  getFirmwareInfo(fwIndex, current, makeSafeCallback(
  [this, current, max, fwIndex, cb = std::move(cb)](MsgResult res, FirmwareInfo&& fi) mutable
  {
    log::debug(Category::Hid,
               "getFirmwareInfo({}, {}, {}) => {}, fi.type = {}, fi.ver = {}, fi.pref = {}",
               fwIndex, max, current, toString(res), to_integral(fi.firmwareType()),
               fi.firmwareVersion(), fi.firmwarePrefix());

    if (res == MsgResult::Ok && fi.firmwareType() == FirmwareInfo::FirmwareType::MainApp)
    {
      if (cb) { cb(res, std::move(fi)); }
      return;
    }

    if (max <= current + 1) {
      if (cb) { cb(res, FirmwareInfo()); }
      return;
    }

    getMainFirmwareInfo(fwIndex, max, static_cast<uint8_t>(current + 1), std::move(cb));
  }));
}

// -------------------------------------------------------------------------------------------------
void FeatureSet::initFromDevice(DeviceId dId, std::function<void(State)> cb)
{
  postSelf([this, dId, cb = std::move(cb)]() mutable
  {
    if (m_connection == nullptr || m_state == State::Initialized || m_state == State::Initializing)
    {
      if (cb) { cb(m_state); }
      return;
    }

    setState(State::Initializing);

    getMainFirmwareInfo(makeSafeCallback(
    [this, dId, cb = std::move(cb)](MsgResult res, FirmwareInfo&& fi) mutable
    {
      log::debug(Category::Hid, "getMainFirmwareInfo() => {}, fi.type = {}", toString(res),
                 to_integral(fi.firmwareType()));

      if (fi.firmwareType() == FirmwareInfo::FirmwareType::MainApp) {
        m_mainFirmwareInfo = std::move(fi);
      }

      // --- Try to load the feature set from the local cache.
      if (res == MsgResult::Ok && m_mainFirmwareInfo.isValid()
          && loadCachedFeatureSet(dId, m_mainFirmwareInfo, m_featureTable))
      {
        log::debug(Category::Hid, "Loaded feature set with {} entries from local cache",
                   m_featureTable.size());
        setState(State::Initialized);
        if (cb) { cb(m_state); }
        return;
      }

      getFeatureCount(makeSafeCallback(
      [this, dId, cb = std::move(cb)](MsgResult countRes, uint8_t featureIndex, uint8_t count) mutable
      {
        log::debug(Category::Hid, "getFeatureCount() => {}, featureIndex = {}, count = {}",
                   toString(countRes), featureIndex, count);

        if (countRes != MsgResult::Ok)
        {
          setState(State::Error);
          if (cb) { cb(m_state); }
          return;
        }

        getFeatureIds(featureIndex, count, makeSafeCallback(
        [this, dId, cb = std::move(cb)](MsgResult idsRes, FeatureTable&& ft)
        {
          if (idsRes != MsgResult::Ok) {
            setState(State::Error);
          }
          else
          {
            m_featureTable = std::move(ft);
            setState(State::Initialized);

            if (m_mainFirmwareInfo.isValid()) {
              cacheFeatureSet(dId, m_mainFirmwareInfo, m_featureTable);
            }
          }

          if (cb) { cb(m_state); }
        })); // getFeatureIds (table)
      })); // getFeatureCount
    })); // getMainFwInfo
  }); // postSelf
}

// -------------------------------------------------------------------------------------------------
void FeatureSet::getFeatureIds(uint8_t featureSetIndex, uint8_t count,
                               std::function<void(MsgResult, FeatureTable&&)> cb)
{
  if (m_connection == nullptr)
  {
    if (cb) { cb(MsgResult::WriteError, FeatureTable{}); } // empty featuretable
    return;
  }

  if (count == 0)
  {
    if (cb) { cb(MsgResult::Ok, FeatureTable{}); } // no count, empty featuretable
    return;
  }

  auto featureTable = std::make_shared<FeatureTable>();

  HidppConnectionInterface::RequestBatch batch;
  for (unsigned i = 1; i <= count; ++i)
  {
    const auto featureIndex = static_cast<uint8_t>(i);
    batch.emplace(HidppConnectionInterface::RequestBatchItem{
      Message(Message::Type::Long, m_connection->deviceIndex(), featureSetIndex, 1,
              Message::Data{featureIndex}),
      [featureTable, featureIndex](MsgResult res, Message&& msg)
      {
        if (res != MsgResult::Ok) { return; }
        const auto featureCode = static_cast<uint16_t>((static_cast<uint16_t>(msg[4]) << 8) | msg[5]);
        const uint8_t featureType = msg[6];
        const bool softwareHidden = (featureType & (1 << 6)) != 0;
        const bool obsoleteFeature = (featureType & (1 << 7)) != 0;
        if (!softwareHidden && !obsoleteFeature) {
          featureTable->emplace(featureCode, featureIndex);
        }
      }
    });
  }

  m_connection->sendRequestBatch(std::move(batch),
  [featureTable, cb = std::move(cb)](std::vector<MsgResult>&& results) {
    if (cb) { cb(results.back(), std::move(*featureTable)); }
  });
}

// -------------------------------------------------------------------------------------------------
bool FeatureSet::featureCodeSupported(FeatureCode fc) const
{
  return m_featureTable.contains(to_integral(fc));
}

// -------------------------------------------------------------------------------------------------
uint8_t FeatureSet::featureIndex(FeatureCode fc) const
{
  const auto it = m_featureTable.find(to_integral(fc));
  return (it == m_featureTable.cend()) ? 0x00 : it->second;
}

// =================================================================================================
FirmwareInfo::FirmwareInfo(Message&& msg)
  : m_rawMsg(std::move(msg))
{}

// -------------------------------------------------------------------------------------------------
FirmwareInfo::FirmwareType FirmwareInfo::firmwareType() const
{
  if (!m_rawMsg.isLong()) { return FirmwareType::Invalid; }

  switch (m_rawMsg[Offset::Payload] & 0xf)
  {
    case 0: return FirmwareType::MainApp;
    case 1: return FirmwareType::Bootloader;
    case 2: return FirmwareType::Hardware;
    default: return FirmwareType::Other;
  }
}

// -------------------------------------------------------------------------------------------------
std::string FirmwareInfo::firmwarePrefix() const
{
  if (!m_rawMsg.isLong()) { return {}; }

  const auto* prefix = &m_rawMsg[Offset::FwPrefix];
  std::string result(reinterpret_cast<const char*>(prefix), 3);
  // Keep printable characters only (the prefix is ASCII, e.g. "RQR")
  std::erase_if(result, [](char c) { return c < 0x20 || c > 0x7e; });
  return result;
}

namespace {
  // Firmware version and build are BCD encoded
  constexpr uint16_t fromBcd(uint8_t msb, uint8_t lsb)
  {
    return static_cast<uint16_t>((lsb & 0xF) + (((lsb >> 4) & 0xF) * 10)
                                 + ((msb & 0xF) * 100) + (((msb >> 4) & 0xF) * 1000));
  }
  static_assert(fromBcd(0x12, 0x34) == 1234);
} // namespace

// -------------------------------------------------------------------------------------------------
uint16_t FirmwareInfo::firmwareVersion() const
{
  if (!m_rawMsg.isLong()) { return 0; }
  return fromBcd(m_rawMsg[Offset::FwVersion], m_rawMsg[Offset::FwVersion + 1]);
}

// -------------------------------------------------------------------------------------------------
uint16_t FirmwareInfo::firmwareBuild() const
{
  if (!m_rawMsg.isLong()) { return 0; }
  return fromBcd(m_rawMsg[Offset::FwBuild], m_rawMsg[Offset::FwBuild + 1]);
}

// -------------------------------------------------------------------------------------------------
const char* toString(FeatureSet::State s)
{
  using State = FeatureSet::State;
  switch (s)
  {
    ENUM_CASE_STRINGIFY(State::Uninitialized);
    ENUM_CASE_STRINGIFY(State::Initialized);
    ENUM_CASE_STRINGIFY(State::Initializing);
    ENUM_CASE_STRINGIFY(State::Error);
  }
  return "State::(unknown)";
}

// -------------------------------------------------------------------------------------------------
const char* toString(FeatureCode fc)
{
  switch (fc)
  {
    ENUM_CASE_STRINGIFY(FeatureCode::Root);
    ENUM_CASE_STRINGIFY(FeatureCode::FeatureSet);
    ENUM_CASE_STRINGIFY(FeatureCode::FirmwareVersion);
    ENUM_CASE_STRINGIFY(FeatureCode::DeviceName);
    ENUM_CASE_STRINGIFY(FeatureCode::Reset);
    ENUM_CASE_STRINGIFY(FeatureCode::DFUControlSigned);
    ENUM_CASE_STRINGIFY(FeatureCode::BatteryStatus);
    ENUM_CASE_STRINGIFY(FeatureCode::UnifiedBattery);
    ENUM_CASE_STRINGIFY(FeatureCode::Haptic);
    ENUM_CASE_STRINGIFY(FeatureCode::PresenterControl);
    ENUM_CASE_STRINGIFY(FeatureCode::Sensor3D);
    ENUM_CASE_STRINGIFY(FeatureCode::ReprogramControlsV4);
    ENUM_CASE_STRINGIFY(FeatureCode::WirelessDeviceStatus);
    ENUM_CASE_STRINGIFY(FeatureCode::SwapCancelButton);
    ENUM_CASE_STRINGIFY(FeatureCode::PointerSpeed);
  }
  return "FeatureCode::(unknown)";
}

// -------------------------------------------------------------------------------------------------
const char* toString(BatteryStatus bs)
{
  switch (bs)
  {
    ENUM_CASE_STRINGIFY(BatteryStatus::AlmostFull);
    ENUM_CASE_STRINGIFY(BatteryStatus::Charging);
    ENUM_CASE_STRINGIFY(BatteryStatus::ChargingError);
    ENUM_CASE_STRINGIFY(BatteryStatus::Discharging);
    ENUM_CASE_STRINGIFY(BatteryStatus::Full);
    ENUM_CASE_STRINGIFY(BatteryStatus::InvalidBattery);
    ENUM_CASE_STRINGIFY(BatteryStatus::SlowCharging);
    ENUM_CASE_STRINGIFY(BatteryStatus::ThermalError);
    ENUM_CASE_STRINGIFY(BatteryStatus::Uninitialized);
  }
  return "BatteryStatus::(unknown)";
}

// -------------------------------------------------------------------------------------------------
const char* toString(Notification n)
{
  switch (n)
  {
    ENUM_CASE_STRINGIFY(Notification::DeviceDisconnection);
    ENUM_CASE_STRINGIFY(Notification::DeviceConnection);
  }
  return "Notification::(unknown)";
}

} // end namespace hidpp
} // namespace projecteur
