#pragma once
// Environment changes, as Cinema's EnvironmentController makes them: its default changes per environment (objects
// that would block the screen are moved or hidden), then the config's environment[] (clones first). Main thread only,
// once per level, after the level's scene has started (Cinema waits for Chroma).

#include "videoconfig.h"

// Resolves the Unity methods. Returns the number missing.
int environment_init(void);

// Changes the loaded level's environment `environment` (scene name, e.g. "BTSEnvironment") for the config in
// `map_dir`.
void environment_apply(const char *environment, const char *map_dir, const VideoConfig *cfg);
