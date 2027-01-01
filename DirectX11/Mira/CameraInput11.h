#pragma once

// Keeps the keys, the mouse and the gamepad from the game while the free camera flies, by the functions of user32 and
// XInput that it reads them with. See qaqr/docs/camera.md.
namespace Mira::Camera11 {
// Once per Present, after Camera::Frame. Hooks are only there from the camera's start to its end.
void Input();
}
