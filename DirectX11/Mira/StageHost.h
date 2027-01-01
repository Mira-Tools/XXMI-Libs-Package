#pragma once

class HackerContext;
class HackerDevice;

namespace Mira {
// Every frame, before Present. Without mira-stage.ini this ends at once.
void StageTick(HackerDevice *device, HackerContext *context);
// The settings and the performances are read again with d3dx.ini.
void StageReload();
}
