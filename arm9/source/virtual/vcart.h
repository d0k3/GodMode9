#pragma once

#include "common.h"
#include "virtual.h"

u32 InitVCartDrive(bool slow_sd); // slow_sd: give the DSpico SD more time to start
void RecheckVCartDrive(void); // read the cart again the next time C: is opened
int ReadVCartDSpicoSectors(void* buffer, u32 sector, u32 count);
int WriteVCartDSpicoSectors(const void* buffer, u32 sector, u32 count);
u64 GetVCartDSpicoSize(void); // size of the DSpico SD in bytes, 0 if not available
bool VCartDSpicoProbeFailed(void); // true if there is a DSpico, but its SD did not start
bool ReadVCartDir(VirtualFile* vfile, VirtualDir* vdir);
int ReadVCartFile(const VirtualFile* vfile, void* buffer, u64 offset, u64 count);
int WriteVCartFile(const VirtualFile* vfile, const void* buffer, u64 offset, u64 count);
u64 GetVCartDriveSize(void);
void GetVCartTypeString(char* typestr);
