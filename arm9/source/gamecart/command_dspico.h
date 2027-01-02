#pragma once

#include "common.h"

// DSpico SD access, needs a normal NTR init (InitCartRead) first
// ROM reads stop working until InitCartRead runs again

bool DSpico_CheckCart(const u8* header, u32 cart_id);
bool DSpico_Enter(u32 settle_ms, bool same_card); // same_card: fail if sector 0 of the microSD changed
void DSpico_Reset(void); // clears the state flags only, used when the cart is initialized again
bool DSpico_IsReady(void);
bool DSpico_IsDirty(void);
int DSpico_ReadSectors(void* buffer, u32 sector, u32 count);
int DSpico_WriteSectors(const void* buffer, u32 sector, u32 count);
u64 DSpico_GetSdSize(void);
