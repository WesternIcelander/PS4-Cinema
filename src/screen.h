#pragma once
// A video screen in the world: a (curved) surface with Unity's VideoPlayer rendering into a RenderTexture, drawn with
// UI/Default writing RGB only (Beat Saber uses the framebuffer alpha as bloom strength: alpha 1 would glow white).
// Opaque (as Cinema with colorBlending off); optionally Cinema's black body behind it.
// Main thread only.

typedef struct Screen Screen;

typedef struct ScreenPlacement {
    float position[3]; // centre of the screen, world space
    float rotation[3]; // Euler angles, degrees
    float height;      // world units; width follows the video's aspect ratio
    float curvature;   // degrees of arc; < 0: automatic (a circle around the player, as Cinema's "curved screen")
    int subsurfaces;   // mesh segments; 0: 32
    int curve_y_axis;  // curve vertically instead
    float bloom;       // glow strength as Cinema's bloom (0..2, 1 = Cinema's default); < 0: 1
    int body;          // 1: a black body behind the screen hides the environment (Cinema's transparency off)
} ScreenPlacement;

// Resolves the Unity methods. Returns 0 if everything was found.
int screen_init(void);

// Creates the screen (hidden) and starts preparing the video at `path` (absolute). NULL on failure.
Screen *screen_create(const char *path, const ScreenPlacement *placement);
void screen_destroy(Screen *s);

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
