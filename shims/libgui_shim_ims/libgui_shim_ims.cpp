#include <binder/IBinder.h>
#include <gui/IGraphicBufferProducer.h>
#include <utils/StrongPointer.h>

extern "C" void _ZN7android7SurfaceC1ERKNS_2spINS_22IGraphicBufferProducerEEEbRKNS1_INS_7IBinderEEE(
    void* thisptr,
    const android::sp<android::IGraphicBufferProducer>& bufferProducer,
    bool controlledByApp,
    const android::sp<android::IBinder>& surfaceControlHandle);

extern "C" void _ZN7android7SurfaceC1ERKNS_2spINS_22IGraphicBufferProducerEEEb(
    void* thisptr,
    const android::sp<android::IGraphicBufferProducer>& bufferProducer,
    bool controlledByApp) {
    android::sp<android::IBinder> handle = nullptr;
    _ZN7android7SurfaceC1ERKNS_2spINS_22IGraphicBufferProducerEEEbRKNS1_INS_7IBinderEEE(
        thisptr, bufferProducer, controlledByApp, handle);
}
