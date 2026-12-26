// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <libminradio/sim/RadioSim.h>
namespace android::hardware::radio::service {
class RadioSim : public minimal::RadioSim {
  public:
    explicit RadioSim(std::shared_ptr<minimal::SlotContext> context);
  protected:
    ::ndk::ScopedAStatus getIccCardStatus(int32_t serial) override;
    ::ndk::ScopedAStatus getImsiForApp(int32_t serial, const std::string& aid) override;
};
}  // namespace android::hardware::radio::service
