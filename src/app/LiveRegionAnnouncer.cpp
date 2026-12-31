#include <initguid.h>

#include "LiveRegionAnnouncer.h"

#include <oleacc.h>
#include <uiautomation.h>

DEFINE_GUID(
    CLSID_AccPropServices,
    0xb5f8350b, 0x0548, 0x48b1,
    0xa6, 0xee, 0x88, 0xbd, 0x00, 0xb4, 0xa5, 0xe7);

DEFINE_GUID(
    LiveSetting_Property_GUID,
    0xc12bcd8e, 0x2a8e, 0x4950,
    0x8a, 0xe7, 0x36, 0x25, 0x11, 0x1d, 0x58, 0xeb);

namespace spokenloom::app {

LiveRegionAnnouncer::~LiveRegionAnnouncer() {
    detach();
}

bool LiveRegionAnnouncer::attach(HWND statusControl) noexcept {
    detach();
    if (statusControl == nullptr || !IsWindow(statusControl)) {
        return false;
    }

    IAccPropServices* properties = nullptr;
    const HRESULT createResult = CoCreateInstance(
        CLSID_AccPropServices,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&properties));
    if (FAILED(createResult) || properties == nullptr) {
        return false;
    }

    VARIANT liveSetting{};
    liveSetting.vt = VT_I4;
    liveSetting.lVal = Polite;

    const HRESULT setResult = properties->SetHwndProp(
        statusControl,
        OBJID_CLIENT,
        CHILDID_SELF,
        LiveSetting_Property_GUID,
        liveSetting);
    if (FAILED(setResult)) {
        properties->Release();
        return false;
    }

    properties_ = properties;
    statusControl_ = statusControl;
    return true;
}

void LiveRegionAnnouncer::announce() const noexcept {
    if (statusControl_ == nullptr || !IsWindow(statusControl_)) {
        return;
    }

    if (properties_ != nullptr) {
        NotifyWinEvent(
            EVENT_OBJECT_LIVEREGIONCHANGED,
            statusControl_,
            static_cast<DWORD>(OBJID_CLIENT),
            CHILDID_SELF);
    } else {
        // Retain a useful MSAA fallback if the live-region property could
        // not be installed on this Windows build.
        NotifyWinEvent(
            EVENT_OBJECT_NAMECHANGE,
            statusControl_,
            static_cast<DWORD>(OBJID_CLIENT),
            CHILDID_SELF);
    }
}

void LiveRegionAnnouncer::detach() noexcept {
    if (properties_ != nullptr) {
        if (statusControl_ != nullptr && IsWindow(statusControl_)) {
            const MSAAPROPID propertiesToClear[] = {
                LiveSetting_Property_GUID
            };
            properties_->ClearHwndProps(
                statusControl_,
                static_cast<DWORD>(OBJID_CLIENT),
                CHILDID_SELF,
                const_cast<MSAAPROPID*>(propertiesToClear),
                ARRAYSIZE(propertiesToClear));
        }

        properties_->Release();
        properties_ = nullptr;
    }
    statusControl_ = nullptr;
}

bool LiveRegionAnnouncer::enabled() const noexcept {
    return properties_ != nullptr && statusControl_ != nullptr &&
        IsWindow(statusControl_);
}

} // namespace spokenloom::app
