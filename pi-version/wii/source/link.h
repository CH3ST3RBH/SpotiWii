// The network connection to the helper.
#pragma once
#include <gctypes.h>
#include "info.h"

typedef enum { LINK_NETWORK, LINK_NO_NETWORK, LINK_CONNECTING, LINK_CONNECTED } LinkState;

void link_start(const u8 address[4], u16 port);
void link_set_address(const u8 address[4]); // reconnects
LinkState link_state(void);
u32 link_own_address(void); // 0 until the network is up
void link_button(char button);
void link_info(SongInfo *out, u64 *received_at);
void link_stop(void);
