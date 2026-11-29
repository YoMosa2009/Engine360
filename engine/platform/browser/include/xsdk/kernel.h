// Engine360 browser backend (origin: Fortnite360 dedicated server stub): the few kernel types the Xbox 360 shim headers (engine/xbox360/include) take
// from xsdk. The dedicated build reuses those headers with engine/dedicated/*.cpp behind them.
#pragma once
#include <stdint.h>
typedef uintptr_t HANDLE;
typedef long NTSTATUS;
#define ERROR_SUCCESS 0
#define ERROR_DEVICE_NOT_CONNECTED 1167
