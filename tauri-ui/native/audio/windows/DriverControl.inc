// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// Included by the PortCls adapter, after minipairs.h.
#include <wdmsec.h>
#include "AudioControl.h"

namespace {
const GUID dkControlClass = {0xc8503508,0x95b3,0x4870,{0x8c,0x39,0x99,0x0c,0xca,0xc4,0x3b,0xbb}};
const PCWSTR dkDeviceNames[] = {L"\\Device\\DeskonnectMicrophone", L"\\Device\\DeskonnectSpeaker"};
const PCWSTR dkDosNames[] = {L"\\DosDevices\\Global\\DeskonnectMicrophone", L"\\DosDevices\\Global\\DeskonnectSpeaker"};
struct DkRoute {
    PDEVICE_OBJECT control;
    PFILE_OBJECT owner;
    PUNKNOWN topology, wave;
    KSPIN_LOCK spin;
    ULONG generation, head, count;
    UCHAR pcm[19200];
};
DkRoute dkRoutes[2];
KMUTEX dkMutex;
PADAPTERCOMMON dkAdapter;
PDRIVER_DISPATCH dkPrevious[IRP_MJ_MAXIMUM_FUNCTION + 1];

void dkReset(DkRoute &r)
{
    KIRQL irql;
    KeAcquireSpinLock(&r.spin, &irql);
    ++r.generation;
    r.head = r.count = 0;
    RtlZeroMemory(r.pcm, sizeof(r.pcm));
    KeReleaseSpinLock(&r.spin, irql);
}
void dkClose(ULONG kind)
{
    auto &r = dkRoutes[kind];
    if (!r.owner) return;
    dkReset(r);
    dkAdapter->RemoveEndpointFilters(kind ? g_RenderEndpoints[0] : g_CaptureEndpoints[0], r.topology, r.wave);
    SAFE_RELEASE(r.topology);
    SAFE_RELEASE(r.wave);
    r.owner = nullptr;
}
} // namespace

ULONG DkGeneration(bool speaker)
{
    KIRQL irql;
    auto &r = dkRoutes[speaker];
    KeAcquireSpinLock(&r.spin, &irql);
    auto value = r.generation;
    KeReleaseSpinLock(&r.spin, irql);
    return value;
}
// The same routine serves bounded buffered user I/O and the nonpaged WaveRT DMA path.
void DkTransfer(bool speaker, ULONG generation, bool push, UCHAR *data, ULONG length)
{
    auto &r = dkRoutes[speaker];
    KIRQL irql;
    KeAcquireSpinLock(&r.spin, &irql);
    if (generation != r.generation || !(generation & 1)) {
        if (!push) RtlZeroMemory(data, length);
    } else {
        constexpr ULONG capacity = sizeof(r.pcm);
        if (push) {
            if (length > capacity) { data += length - capacity; length = capacity; }
            const ULONG overflow = length > capacity - r.count ? length - (capacity - r.count) : 0;
            r.head = (r.head + overflow) % capacity; r.count -= overflow;
            const ULONG tail = (r.head + r.count) % capacity;
            const ULONG first = min(length, capacity - tail);
            RtlCopyMemory(r.pcm + tail, data, first); RtlCopyMemory(r.pcm, data + first, length - first);
            r.count += length;
        } else {
            const ULONG n = min(length, r.count);
            const ULONG first = min(n, capacity - r.head);
            RtlCopyMemory(data, r.pcm + r.head, first); RtlCopyMemory(data + first, r.pcm, n - first);
            RtlZeroMemory(data + n, length - n);
            r.head = (r.head + n) % capacity; r.count -= n;
        }
    }
    KeReleaseSpinLock(&r.spin, irql);
}

namespace {
NTSTATUS dkDispatch(PDEVICE_OBJECT device, PIRP irp)
{
    const auto stack = IoGetCurrentIrpStackLocation(irp);
    if (device->DeviceType != DK_AUDIO_TYPE) return dkPrevious[stack->MajorFunction](device, irp);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL || (stack->MajorFunction != IRP_MJ_CREATE && stack->MajorFunction != IRP_MJ_CLEANUP &&
        stack->MajorFunction != IRP_MJ_CLOSE && stack->MajorFunction != IRP_MJ_DEVICE_CONTROL)) {
        irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        irp->IoStatus.Information = 0;
        IoCompleteRequest(irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }
    NTSTATUS status = STATUS_DEVICE_NOT_READY;
    ULONG transferred = 0;
    KeWaitForSingleObject(&dkMutex, Executive, KernelMode, FALSE, nullptr);
    for (ULONG kind = 0; kind < 2; ++kind) {
        auto &r = dkRoutes[kind];
        if (device != r.control || !dkAdapter) continue;
        const auto file = stack->FileObject;
        switch (stack->MajorFunction) {
        case IRP_MJ_CREATE:
        case IRP_MJ_CLOSE:
            status = STATUS_SUCCESS; break;
        case IRP_MJ_CLEANUP:
            if (r.owner == file) dkClose(kind);
            status = STATUS_SUCCESS; break;
        case IRP_MJ_DEVICE_CONTROL: {
            const auto &io = stack->Parameters.DeviceIoControl;
            if (io.IoControlCode == DK_AUDIO_START) {
                if (r.owner) { status = STATUS_DEVICE_BUSY; break; }
                dkReset(r);
                status = dkAdapter->InstallEndpointFilters(nullptr, kind ? g_RenderEndpoints[0] : g_CaptureEndpoints[0],
                    nullptr, &r.topology, &r.wave, nullptr, nullptr);
                if (NT_SUCCESS(status)) r.owner = file;
                else dkReset(r);
            } else if (io.IoControlCode == DK_AUDIO_PCM && r.owner == file) {
                const auto size = kind ? io.OutputBufferLength : io.InputBufferLength;
                if (!size || size > 8192 || size % (kind ? 4 : 2) || !irp->AssociatedIrp.SystemBuffer) {
                    status = STATUS_INVALID_BUFFER_SIZE; break;
                }
                DkTransfer(kind != 0, DkGeneration(kind != 0), !kind, static_cast<UCHAR *>(irp->AssociatedIrp.SystemBuffer), size);
                transferred = kind ? size : 0;
                status = STATUS_SUCCESS;
            } else status = STATUS_INVALID_DEVICE_REQUEST;
            break;
        }
        default: status = STATUS_INVALID_DEVICE_REQUEST; break;
        }
        break;
    }
    KeReleaseMutex(&dkMutex, FALSE);
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = transferred;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}
void dkHook(PDRIVER_OBJECT driver)
{
    KeInitializeMutex(&dkMutex, 0);
    for (auto &r : dkRoutes) KeInitializeSpinLock(&r.spin);
    for (ULONG code = 0; code <= IRP_MJ_MAXIMUM_FUNCTION; ++code) { dkPrevious[code] = driver->MajorFunction[code]; driver->MajorFunction[code] = dkDispatch; }
}
void dkRemoveControls()
{
    for (ULONG kind = 0; kind < 2; ++kind) {
        auto &r = dkRoutes[kind];
        if (!r.control) continue;
        dkClose(kind);
        UNICODE_STRING link;
        RtlInitUnicodeString(&link, dkDosNames[kind]);
        IoDeleteSymbolicLink(&link);
        IoDeleteDevice(r.control); r.control = nullptr;
    }
    dkAdapter = nullptr;
}
NTSTATUS dkAttach(PDRIVER_OBJECT driver, PADAPTERCOMMON adapter)
{
    KeWaitForSingleObject(&dkMutex, Executive, KernelMode, FALSE, nullptr);
    if (dkAdapter) { KeReleaseMutex(&dkMutex, FALSE); return STATUS_DEVICE_BUSY; }
    dkAdapter = adapter;
    NTSTATUS status = STATUS_SUCCESS;
    for (ULONG kind = 0; kind < 2; ++kind) {
        UNICODE_STRING name, link;
        RtlInitUnicodeString(&name, dkDeviceNames[kind]);
        RtlInitUnicodeString(&link, dkDosNames[kind]);
        UNICODE_STRING acl = RTL_CONSTANT_STRING(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)");
        auto &r = dkRoutes[kind];
        status = IoCreateDeviceSecure(driver, 0, &name, DK_AUDIO_TYPE, FILE_DEVICE_SECURE_OPEN, FALSE, &acl, &dkControlClass, &r.control);
        if (!NT_SUCCESS(status)) break;
        status = IoCreateSymbolicLink(&link, &name);
        if (!NT_SUCCESS(status)) { IoDeleteDevice(r.control); r.control = nullptr; break; }
        r.control->Flags &= ~DO_DEVICE_INITIALIZING;
    }
    if (!NT_SUCCESS(status)) dkRemoveControls();
    KeReleaseMutex(&dkMutex, FALSE);
    return status;
}
void dkDetach(PADAPTERCOMMON adapter)
{
    KeWaitForSingleObject(&dkMutex, Executive, KernelMode, FALSE, nullptr);
    if (dkAdapter == adapter) dkRemoveControls();
    KeReleaseMutex(&dkMutex, FALSE);
}
}
