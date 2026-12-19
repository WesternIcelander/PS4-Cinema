#pragma once
// The menu (step 5): the level detail panel with the video's state and a Download button (see menu.c). Main thread.

// Installs the game hooks (call from the bridge's ready callback). Returns the number that failed.
int menu_install_hooks(void);
// Every frame (from the tick).
void menu_tick(void);
// CustomMaps' custommaps_menu_flow_coordinator (the main menu's flow coordinator), for the settings dialog.
void menu_set_flow_fn(void *fn);
// The mod menu button's callback (custommaps_menu_fn): the settings dialog.
void menu_open_settings(void *context);
