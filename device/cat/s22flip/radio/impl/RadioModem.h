// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <libminradio/modem/RadioModem.h>
namespace android::hardware::radio::service {
class RadioModem : public minimal::RadioModem {
  public:
    explicit RadioModem(std::shared_ptr<minimal::SlotContext> context);
  protected:
    ::ndk::ScopedAStatus getImei(int32_t serial) override;
};
}  // namespace android::hardware::radio::service
