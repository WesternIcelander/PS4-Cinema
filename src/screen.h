#pragma once
// A video screen in the world: a (curved) surface with Unity's VideoPlayer rendering into a RenderTexture, drawn with
// UI/Default writing RGB only (Beat Saber uses the framebuffer alpha as bloom strength: alpha 1 would glow white).
// Opaque, as Cinema with colorBlending off.
// Main thread only.

typedef struct Screen Screen;

typedef struct ScreenPlacement {
    float position[3]; // centre of the screen, world space
    float rotation[3]; // Euler angles, degrees
    float height;      // world units; width follows the video's aspect ratio
    float curvature;   // degrees of arc; < 0: automatic (a circle around the player, as Cinema's "curved screen")
    int subsurfaces;   // mesh segments; 0: 32
    int curve_y_axis;  // curve vertically instead
} ScreenPlacement;

// The config's vignette (step 9).
#define VIGNETTE_RECTANGULAR 1
#define VIGNETTE_ELLIPTICAL  2
typedef struct ScreenVignette {
    int type;               // 0 none, VIGNETTE_RECTANGULAR or VIGNETTE_ELLIPTICAL
    float radius, softness; // 0..1, as Cinema's
    int black;              // fade the edges to black, not see-through (transparency: false)
} ScreenVignette;

// A copy of the screen (the config's additionalScreens, step 6): as Cinema, the same surface and video somewhere
// else. Unset values keep the main screen's position and rotation and a scale of 1; position and rotation are world
// space, the scale multiplies the main screen's size.
typedef struct ScreenCopy {
    int has_position, has_rotation, has_scale;
    float position[3], rotation[3], scale[3];
} ScreenCopy;

#define SCREEN_MAX_COPIES 32

// Sets the vignette, before the screen is READY (the surface is built with it).
void screen_set_vignette(Screen *s, const ScreenVignette *vignette);

// Resolves the Unity methods. Returns 0 if everything was found.
int screen_init(void);

// Creates the screen (hidden) and starts preparing the video at `path` (absolute). NULL on failure.
Screen *screen_create(const char *path, const ScreenPlacement *placement);
void screen_destroy(Screen *s);
// Sets the copies (at most SCREEN_MAX_COPIES), before the screen is READY: they are built with the surface.
void screen_set_copies(Screen *s, const ScreenCopy *copies, int count);

typedef enum { SCREEN_PREPARING, SCREEN_READY, SCREEN_FAILED } ScreenState;
// Call every frame: finishes setup once the video is prepared (texture, aspect ratio, the size limit).
ScreenState screen_update(Screen *s);

// Video details, valid once READY.
double screen_length(Screen *s);

void screen_set_visible(Screen *s, int visible);
void screen_set_brightness(Screen *s, float brightness); // 0 black .. 1 full
void screen_play(Screen *s);
void screen_pause(Screen *s);
int screen_is_playing(Screen *s);
double screen_time(Screen *s);
void screen_seek(Screen *s, double seconds);
void screen_set_speed(Screen *s, float speed);
