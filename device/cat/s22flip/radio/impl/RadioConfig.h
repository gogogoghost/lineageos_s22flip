// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <libminradio/config/RadioConfig.h>
namespace android::hardware::radio::service {
class RadioConfig : public minimal::RadioConfig {
  protected:
    ::ndk::ScopedAStatus getSimSlotsStatus(int32_t serial) override;
};
}  // namespace android::hardware::radio::service
