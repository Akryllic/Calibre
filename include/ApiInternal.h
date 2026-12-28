#pragma once

#include "CalibreAPI.h"

namespace Api
{
    [[nodiscard]] bool HasPreModifiers() noexcept;
    [[nodiscard]] bool HasPostCallbacks() noexcept;
    void DispatchPreCrit(CalibrePreCritContext& a_context) noexcept;
    void DispatchPostCrit(const CalibrePostCritEvent& a_event) noexcept;
    void DispatchPostureEvent(const CalibrePostureEvent& a_event, const char* a_subtype) noexcept;
}
