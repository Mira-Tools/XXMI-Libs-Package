# Motion library

VMD parsing, the standard MikuMikuDance skeleton with its leg IK or that of a `.pmx` model, retargeting,
hands that hold on to something, parts that the mouse pulls, the library of performances and the clock.

Copied from `src/motion` of [Mira-Tools/EFMR](https://github.com/Mira-Tools/EFMR) at `605ad8d`, under
the MIT License in `LICENSE`. `vector_math.h` is the part of its `src/game/camera_math.h`
that the library uses. Nothing here depends on a game engine or a graphics API.

Changes against the source:

- The namespace is `mira::motion`, and the mathematics `mira::math`.
- `Retarget::solve` stops at the pose in `positions()` and `rotations()`. `apply` calls it and then lists
  the placements as before.
- `read_vmd` and `read_pmx` open the file themselves.
- The music player is left out: `Mira/AudioMusic.h` is the one of this runtime.
- Dances converted from EFF packages (`baked`) are left out: they are poses in the axes of Endfield's own
  bones, which a skeleton worked out from bone tables does not have. So are the skirts (`chain`), for which
  `Mira/rig/swing.*` stands here, the bone rules, the expressions of Endfield's faces, and the names of characters in
  `set.ini`.
- `Retarget::solve` takes the length of the steps, and the clock the speed of the motion.
- `formation.*` is new: where the dancers of one work stand, without their steps.
- `Retarget::plant` takes the direction of the knee from the front of the thigh while the leg is nearly straight.

The sources hold names in Japanese and must be compiled with `/utf-8`.
