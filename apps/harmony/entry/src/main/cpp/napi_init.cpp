#include <napi/native_api.h>
#include "mobile_session.h"
#include <string>

namespace {
napi_value DirectEndpoint(napi_env env, napi_callback_info info) {
  napi_value args[2], result;
  size_t count = 2, size = 0;
  bool domain_only = false;
  char input[261]{};
  std::string endpoint;
  if (napi_get_cb_info(env, info, &count, args, nullptr, nullptr) == napi_ok &&
      count >= 1 &&
      (count == 1 ||
       napi_get_value_bool(env, args[1], &domain_only) == napi_ok) &&
      napi_get_value_string_utf8(env, args[0], nullptr, 0, &size) == napi_ok &&
      size < sizeof(input) &&
      napi_get_value_string_utf8(env, args[0], input, sizeof(input), &size) ==
          napi_ok)
    endpoint = crossdesk::harmony::MobileDirectEndpoint(
        std::string(input, size), domain_only);
  napi_create_string_utf8(env, endpoint.data(), endpoint.size(), &result);
  return result;
}
napi_value NearbyDevices(napi_env env, napi_callback_info info) {
  size_t count = 1;
  napi_value argument, result;
  bool active = false;
  if (napi_get_cb_info(env, info, &count, &argument, nullptr, nullptr) != napi_ok ||
      count != 1 || napi_get_value_bool(env, argument, &active) != napi_ok) {
    napi_throw_type_error(env, nullptr, "Expected discovery state");
    return nullptr;
  }
  const auto devices = crossdesk::harmony::MobileNearbyDevices(active);
  if (napi_create_array_with_length(env, devices.size(), &result) != napi_ok)
    return nullptr;
  for (size_t i = 0; i < devices.size(); ++i) {
    const auto& addresses = devices[i];
    napi_value row;
    if (napi_create_array_with_length(env, addresses.size(), &row) != napi_ok)
      return nullptr;
    for (size_t j = 0; j < addresses.size(); ++j) {
      napi_value item;
      if (napi_create_string_utf8(env, addresses[j].data(), addresses[j].size(), &item) != napi_ok ||
          napi_set_element(env, row, static_cast<uint32_t>(j), item) != napi_ok)
        return nullptr;
    }
    if (napi_set_element(env, result, static_cast<uint32_t>(i), row) != napi_ok)
      return nullptr;
  }
  return result;
}
napi_value TrustKey(napi_env env, napi_callback_info) {
  try {
    const auto seed = crossdesk::harmony::MobileGenerateTrustKey();
    napi_value result;
    napi_create_string_utf8(env, seed.data(), seed.size(), &result);
    return result;
  } catch (const std::exception&) {
    napi_throw_error(env, nullptr, "Device signing identity unavailable"); return nullptr;
  }
}
napi_value TrustInfo(napi_env env, napi_callback_info info) {
  size_t count = 2; napi_value arguments[2];
  if (napi_get_cb_info(env, info, &count, arguments, nullptr, nullptr) != napi_ok || count != 2) {
    napi_throw_type_error(env, nullptr, "Expected device identity and public ID"); return nullptr;
  }
  std::string values[2];
  for (size_t i = 0; i < 2; ++i) {
    size_t size = 0;
    if (napi_get_value_string_utf8(env, arguments[i], nullptr, 0, &size) != napi_ok || size > 128) {
      napi_throw_type_error(env, nullptr, "Invalid device identity"); return nullptr;
    }
    values[i].resize(size + 1);
    napi_get_value_string_utf8(env, arguments[i], values[i].data(), values[i].size(), &size);
    values[i].resize(size);
  }
  try {
    const auto info = crossdesk::harmony::MobileTrustInfo(values[0], values[1]);
    napi_value result;
    napi_create_string_utf8(env, info.data(), info.size(), &result);
    return result;
  } catch (const std::exception&) {
    napi_throw_error(env, nullptr, "Device signing identity unavailable"); return nullptr;
  }
}
napi_value Command(napi_env env, napi_callback_info info) {
  size_t count = 1; napi_value argument;
  if (napi_get_cb_info(env, info, &count, &argument, nullptr, nullptr) != napi_ok || count != 1) {
    napi_throw_type_error(env, nullptr, "Expected a JSON command string"); return nullptr;
  }
  size_t size = 0;
  if (napi_get_value_string_utf8(env, argument, nullptr, 0, &size) != napi_ok || size > 1024 * 1024) {
    napi_throw_type_error(env, nullptr, "Invalid command"); return nullptr;
  }
  std::string value(size + 1, '\0');
  napi_get_value_string_utf8(env, argument, value.data(), value.size(), &size); value.resize(size);
  crossdesk::harmony::MobileCommand(value);
  napi_value result; napi_get_undefined(env, &result); return result;
}
napi_value Poll(napi_env env, napi_callback_info) {
  const std::string data = crossdesk::harmony::MobilePoll();
  napi_value result;
  napi_create_string_utf8(env, data.data(), data.size(), &result); return result;
}
napi_value Init(napi_env env, napi_value exports) {
  napi_property_descriptor properties[] = {
    {"mobileDirectEndpoint", nullptr, DirectEndpoint, nullptr, nullptr, nullptr, napi_default, nullptr},
    {"mobileNearbyDevices", nullptr, NearbyDevices, nullptr, nullptr, nullptr, napi_default, nullptr},
    {"mobileGenerateTrustKey", nullptr, TrustKey, nullptr, nullptr, nullptr, napi_default, nullptr},
    {"mobileTrustInfo", nullptr, TrustInfo, nullptr, nullptr, nullptr, napi_default, nullptr},
    {"mobileCommand", nullptr, Command, nullptr, nullptr, nullptr, napi_default, nullptr},
    {"mobilePoll", nullptr, Poll, nullptr, nullptr, nullptr, napi_default, nullptr}};
  napi_define_properties(env, exports, sizeof(properties) / sizeof(properties[0]), properties);
  napi_add_env_cleanup_hook(env, [](void*) {
    crossdesk::harmony::MobileNearbyDevices(false);
    crossdesk::harmony::MobileShutdown();
  }, nullptr);
  return exports;
}
napi_module module = {1, 0, nullptr, Init, "crossdesk", nullptr, {0}};
}
extern "C" __attribute__((constructor)) void RegisterCrossDesk() { napi_module_register(&module); }
