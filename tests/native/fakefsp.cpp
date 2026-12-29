// Ersatz fuer winfsp-x64.dll im Testprogramm: kein Treiber, kein echtes Laufwerk. Eingehaengt wird nur in
// einer Liste; die Tests rufen die Rueckrufe von RamFs selbst auf (wie es der Treiber taete).
#define HOOK_IMPL
#include "hooks.h"
#include "fakefsp.h"
#include <cstdlib>

namespace fake {
std::mutex mu;
std::map<wchar_t, FSP_FILE_SYSTEM*> mounts;
std::atomic<int> failMount{ 0 };
std::atomic<int> mountDelayMs{ 0 };
bool Mounted(wchar_t l) { std::lock_guard<std::mutex> g(mu); return mounts.count(l) != 0; }
size_t MountCount() { std::lock_guard<std::mutex> g(mu); return mounts.size(); }
}

extern "C" {

NTSTATUS FspFileSystemCreate(PWSTR, const FSP_FSCTL_VOLUME_PARAMS*, const FSP_FILE_SYSTEM_INTERFACE* itf, FSP_FILE_SYSTEM** out)
{
    auto* fs = (FSP_FILE_SYSTEM*)calloc(1, sizeof(FSP_FILE_SYSTEM));
    if (!fs) return STATUS_INSUFFICIENT_RESOURCES;
    fs->Interface = itf;
    *out = fs;
    return STATUS_SUCCESS;
}
VOID FspFileSystemDelete(FSP_FILE_SYSTEM* fs) { free(fs->MountPoint); free(fs); }
NTSTATUS FspFileSystemSetMountPoint(FSP_FILE_SYSTEM* fs, PWSTR mp)
{
    if (int d = fake::mountDelayMs.load()) Sleep(d);
    if (fake::failMount.load() > 0) { fake::failMount--; return STATUS_ACCESS_DENIED; }
    hook::NewPause pause;
    std::lock_guard<std::mutex> g(fake::mu);
    if (!fake::mounts.emplace(mp[0], fs).second) return STATUS_OBJECT_NAME_COLLISION;
    fs->MountPoint = _wcsdup(mp);
    return STATUS_SUCCESS;
}
VOID FspFileSystemRemoveMountPoint(FSP_FILE_SYSTEM* fs)
{
    std::lock_guard<std::mutex> g(fake::mu);
    if (fs->MountPoint) fake::mounts.erase(fs->MountPoint[0]);
}
NTSTATUS FspFileSystemStartDispatcher(FSP_FILE_SYSTEM*, ULONG) { return STATUS_SUCCESS; }
VOID FspFileSystemStopDispatcher(FSP_FILE_SYSTEM*) {}
FSP_FILE_SYSTEM_OPERATION_CONTEXT* FspFileSystemGetOperationContext(VOID) { return nullptr; }
NTSTATUS FspFileSystemNotifyBegin(FSP_FILE_SYSTEM*, ULONG) { return STATUS_SUCCESS; }
NTSTATUS FspFileSystemNotifyEnd(FSP_FILE_SYSTEM*) { return STATUS_SUCCESS; }
NTSTATUS FspFileSystemNotify(FSP_FILE_SYSTEM*, FSP_FSCTL_NOTIFY_INFO*, SIZE_T) { return STATUS_SUCCESS; }
BOOLEAN FspFileSystemAddNotifyInfo(FSP_FSCTL_NOTIFY_INFO*, PVOID, ULONG, PULONG) { return TRUE; }
BOOLEAN FspFileSystemAddDirInfo(FSP_FSCTL_DIR_INFO*, PVOID, ULONG, PULONG) { return TRUE; }
BOOLEAN FspFileSystemAddStreamInfo(FSP_FSCTL_STREAM_INFO*, PVOID, ULONG, PULONG) { return TRUE; }
NTSTATUS FspFileSystemCanReplaceReparsePoint(PVOID, SIZE_T, PVOID, SIZE_T) { return STATUS_SUCCESS; }
BOOLEAN FspFileSystemFindReparsePoint(FSP_FILE_SYSTEM*,
    NTSTATUS (*)(FSP_FILE_SYSTEM*, PVOID, PWSTR, BOOLEAN, PVOID, PSIZE_T), PVOID, PWSTR, PUINT32) { return FALSE; }
NTSTATUS FspFileSystemResolveReparsePoints(FSP_FILE_SYSTEM*,
    NTSTATUS (*)(FSP_FILE_SYSTEM*, PVOID, PWSTR, BOOLEAN, PVOID, PSIZE_T), PVOID, PWSTR, UINT32, BOOLEAN,
    PIO_STATUS_BLOCK, PVOID, PSIZE_T) { return STATUS_INVALID_DEVICE_REQUEST; }
NTSTATUS FspSetSecurityDescriptor(PSECURITY_DESCRIPTOR, SECURITY_INFORMATION, PSECURITY_DESCRIPTOR, PSECURITY_DESCRIPTOR*) { return STATUS_NOT_IMPLEMENTED; }
VOID FspDeleteSecurityDescriptor(PSECURITY_DESCRIPTOR, NTSTATUS (*)()) {}
NTSTATUS FspNtStatusFromWin32(DWORD e) { return e ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS; }
DWORD FspWin32FromNtStatus(NTSTATUS st) { return st == STATUS_DISK_FULL ? ERROR_DISK_FULL : ERROR_GEN_FAILURE; }

}
