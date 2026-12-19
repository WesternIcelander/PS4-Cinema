// The bundled video configs (bundled/configs.json, from Kevga's Cinema, GPL v3: see bundled/README.md), built into the
// plugin as a NUL-terminated string.
__asm__(".section .rodata\n"
        ".global cn_bundled_configs\n"
        "cn_bundled_configs:\n"
        ".incbin \"bundled/configs.json\"\n"
        ".byte 0\n"
        ".previous\n");
