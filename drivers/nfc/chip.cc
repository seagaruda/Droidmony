// libvendor_ext_nfc_service.z.so: tells libnfc_vendor_adaptor.z.so which chip there is, and so which library to load (nfc.cc). HUAWEI's asks the kernel, which has no such files here.
#include "link.h"
EXPORT const char*GetChipType(){ return "msh"; }
EXPORT const char*GetNfcHalFuncNameSuffix(const char*){ return ""; }
EXPORT void CheckFirmwareUpdate(){}
EXPORT void UpdateNfcOpenStatus(const char*,int){}
EXPORT int CheckNfcBootloaderStatus(){ return 1; } // 0: the chip waits for a firmware
