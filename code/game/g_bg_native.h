// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"
extern "C" {
#include "g_world.h"
}

/** The native functions of bg/bg.c. */
struct BgUnit : GuestCall {
    void bgTileSetPortalNums();
    void bgPortalDisable();
    void bgPortalEnable();
    void bgTileSetRoomNums();
    void bgTileSetTextureNums();
    void bgRoomGetLevel();
    void bgGetFloors();
    void bgGetWalls();
    void bgGetGlass();
    void bgGetVolume();
    void bgGetNeighbours();
    void isroomvisible();
    void isRoomVisibleByAnyPlayer();
    void bgIsAnyRoomsVisibleByPlayer();
    void bgGfx();
};

/** The room views of one player, starting at a room. */
RoomView *room_views(const GuestCall &call, uint32_t player, uint32_t room, uint32_t n);
