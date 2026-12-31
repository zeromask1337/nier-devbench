#pragma once

#include <cstdio>
#include <d3d11.h>

class Resources;

// Consumes one reference. Repeated wrapping of the same immediate context
// returns the same COM identity. Supply the original context to the functions
// below, including for all resource snapshots and playback.
ID3D11DeviceContext* wrapContext(ID3D11DeviceContext* real);

// One immediate-context thread. Start after Present, stop before the next
// Present. Capture errors are reported at the boundary, never to the game.
void startCommands(Resources& resources, ID3D11DeviceContext* real);
void stopCommands(FILE* file);

// Playback borrows the objects in resources until resetCommands().
void readCommands(Resources& resources, FILE* file);
void playCommands(ID3D11DeviceContext* real);
void resetCommands();
