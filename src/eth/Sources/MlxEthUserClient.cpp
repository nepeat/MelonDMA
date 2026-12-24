#include <string.h>

#include <DriverKit/IOLib.h>
#include <DriverKit/IOUserClient.h>
#include <DriverKit/OSData.h>

#include "MlxEthUCIO.h"

class MlxEthDriver;

struct MlxEthUserClient_IVars {
    MlxEthDriver *driver;
    IOLock       *lock;     /* serializes methods against Detach */
};

#include "MlxEthDriver.h"
#include "MlxEthUserClient.h"

bool
MlxEthUserClient::init()
{
    if (!super::init()) return false;
    ivars = IONewZero(MlxEthUserClient_IVars, 1);
    if (!ivars) return false;
    ivars->lock = IOLockAlloc();
    return ivars->lock != NULL;
}

void
MlxEthUserClient::free()
{
    if (ivars) {
        if (ivars->lock) IOLockFree(ivars->lock);
        IODelete(ivars, MlxEthUserClient_IVars, 1);
    }
    super::free();
}

kern_return_t
IMPL(MlxEthUserClient, Start)
{
    kern_return_t kr = Start(provider, SUPERDISPATCH);
    if (kr != kIOReturnSuccess) return kr;
    ivars->driver = OSDynamicCast(MlxEthDriver, provider);
    if (!ivars->driver) { (void)Stop(provider, SUPERDISPATCH); return kIOReturnNoDevice; }
    return kIOReturnSuccess;
}

kern_return_t
IMPL(MlxEthUserClient, Stop)
{
    IOLockLock(ivars->lock);
    MlxEthDriver *driver = ivars->driver;
    ivars->driver = NULL;
    IOLockUnlock(ivars->lock);
    if (driver) driver->ClientGone(this);
    return Stop(provider, SUPERDISPATCH);
}

void
MlxEthUserClient::Detach()
{
    IOLockLock(ivars->lock);
    ivars->driver = NULL;
    IOLockUnlock(ivars->lock);
}

kern_return_t
MlxEthUserClient::ExternalMethod(uint64_t selector, IOUserClientMethodArguments *a,
                                 const IOUserClientMethodDispatch *, OSObject *, void *)
{
    static const struct { uint32_t in, out; } sizes[kMlxEthMethodCount] = {
        { 0, sizeof(struct mlxeth_probe) },
        { sizeof(struct mlxeth_req), sizeof(struct mlxeth_status) },
        { sizeof(struct mlxeth_req), sizeof(struct mlxeth_status) },
        { sizeof(struct mlxeth_req), sizeof(struct mlxeth_status) },
        { sizeof(struct mlxeth_req), sizeof(struct mlxeth_hca) },
        { sizeof(struct mlxeth_cap_req), sizeof(struct mlxeth_cap) },
        { sizeof(struct mlxeth_req), sizeof(struct mlxeth_status) },
        { sizeof(struct mlxeth_req), sizeof(struct mlxeth_status) },
        { sizeof(struct mlxeth_req), sizeof(struct mlxeth_net) },
    };
    if (!a || selector >= kMlxEthMethodCount) return kIOReturnUnsupported;
    const size_t inLength = a->structureInput ? a->structureInput->getLength() : 0;
    const uint32_t outLength = sizes[selector].out;
    if (a->scalarInputCount || a->structureInputDescriptor || a->structureOutputDescriptor ||
        inLength != sizes[selector].in || a->structureOutputMaximumSize < outLength)
        return kIOReturnBadArgument;

    void *out = IOMallocZero(outLength);
    if (!out) return kIOReturnNoMemory;
    kern_return_t kr = kIOReturnSuccess;
    IOLockLock(ivars->lock);
    MlxEthDriver *driver = ivars->driver;
    const struct mlxeth_req *req = inLength
        ? (const struct mlxeth_req *)a->structureInput->getBytesNoCopy() : NULL;
    if (!driver) kr = kIOReturnNotAttached;
    else if (req && (req->abi != MLXETH_ABI || req->generation != driver->Generation()))
        kr = kIOReturnBadArgument;
    else switch (selector) {
    case kMlxEthProbe:
        (void)driver->Probe((struct mlxeth_probe *)out);
        break;
    case kMlxEthDetach:
        ((struct mlxeth_status *)out)->status = (uint32_t)driver->Detach();
        break;
    case kMlxEthUp:
        ((struct mlxeth_status *)out)->status = (uint32_t)driver->HcaUp();
        break;
    case kMlxEthDown:
        ((struct mlxeth_status *)out)->status = (uint32_t)driver->HcaDown();
        break;
    case kMlxEthGetHca:
        driver->GetHca((struct mlxeth_hca *)out);
        break;
    case kMlxEthGetCap:
        driver->GetCap((const struct mlxeth_cap_req *)req, (struct mlxeth_cap *)out);
        break;
    case kMlxEthNetUp:
        ((struct mlxeth_status *)out)->status = (uint32_t)driver->NetUp(req->offloads_off);
        break;
    case kMlxEthNetDown:
        ((struct mlxeth_status *)out)->status = (uint32_t)driver->NetDown();
        break;
    case kMlxEthGetNet:
        driver->GetNet((struct mlxeth_net *)out);
        break;
    }
    IOLockUnlock(ivars->lock);
    if (kr == kIOReturnSuccess) {
        a->structureOutput = OSData::withBytes(out, outLength);
        if (!a->structureOutput) kr = kIOReturnNoMemory;
    }
    IOFree(out, outLength);
    return kr;
}
