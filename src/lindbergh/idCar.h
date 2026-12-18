#pragma once
#include <stddef.h>

// Per-build addresses for idCar.c (see there).
typedef struct
{
    size_t execMoriCar;  // cMoriCar::execMoriCar
    size_t prologueSize; // whole instructions at its start, at least 5 bytes
    size_t slipTable;    // float[12] by car category
    size_t speedTable;   // float[12] by car category
    size_t slipScale;    // float, negative
    size_t speedScale;   // float, negative
    size_t physics;      // car offset of the physics object pointer
    size_t category;     // car offset of the category (0..11)
    size_t speed;        // physics offset of the speed in m/s; the normalised speed is 0xc after it
} IdCarAddresses;

void startIdCar(const IdCarAddresses *addresses);
void drawIdPenaltyHud(void);
