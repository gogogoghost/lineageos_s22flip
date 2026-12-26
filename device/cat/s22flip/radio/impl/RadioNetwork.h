// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <libminradio/network/RadioNetwork.h>
namespace android::hardware::radio::service {
class RadioNetwork : public minimal::RadioNetwork {
  public:
    using minimal::RadioNetwork::RadioNetwork;
  protected:
    ::ndk::ScopedAStatus getDataRegistrationState(int32_t serial) override;
    ::ndk::ScopedAStatus getSignalStrength(int32_t serial) override;
    ::ndk::ScopedAStatus setNetworkSelectionModeAutomatic(int32_t serial) override;
    ::ndk::ScopedAStatus setNetworkSelectionModeManual(
            int32_t serial, const std::string& opNumeric,
            aidl::android::hardware::radio::AccessNetwork ran) override;
    ::ndk::ScopedAStatus getNetworkSelectionMode(int32_t serial) override;
  private:
    bool mManual = false;
};
}  // namespace android::hardware::radio::service
