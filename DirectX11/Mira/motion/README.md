# Motion library

VMD parsing, the standard MikuMikuDance skeleton with its leg IK, retargeting, the library of
performances and the clock.

Copied from `src/motion` of [Mira-Tools/EFMR](https://github.com/Mira-Tools/EFMR) at `b2e838d`, under
the MIT License in `LICENSE`. `vector_math.h` is the part of its `src/game/camera_math.h`
that the library uses. Nothing here depends on a game engine or a graphics API.

Changes against the source:

- The namespace is `mira::motion`, and the mathematics `mira::math`.
- `Retarget::solve` leaves the pose in `joints()` and `turns()`. `apply` calls it and then lists the
  placements as before.
- `read_vmd` opens the file itself.
- The music player is left out: `Mira/AudioMusic.h` is the one of this runtime.
- `Retarget::plant` takes the direction of the knee from the front of the thigh while the leg is nearly straight.

The sources hold names in Japanese and must be compiled with `/utf-8`.
