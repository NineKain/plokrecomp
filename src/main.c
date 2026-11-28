/*
 * Plok — desktop host shim.
 *
 * Identity and hooks, nothing else. The host itself is the framework's
 * (snesrecomp/runner/src/desktop/host_main.h): the pre-boot launcher, ROM
 * resolution and digest checks, config.ini and keybinds.ini, the window and
 * the SDL / OpenGL presenters, audio, gamepads, the in-game save-state
 * browser and rewind filmstrip, the OSD, the pacing clock, crash handlers and
 * the post-mortem report, mod packages, Generate & rebuild, and the netplay
 * barrier when the project is built with it. A fix there reaches this
 * project on a submodule pull; nothing in this file needs to change for it.
 *
 * This file used to BE the host -- a ~700-line copy made at scaffold time --
 * so every project scaffolded before a fix kept the bug. Two ports of the
 * same game, a week apart, had different hosts.
 *
 * Nothing here ever ships a ROM. The player supplies one; the host makes
 * that easy (launcher, then positional argument, then a copy beside the
 * executable, then the rom.cfg cache, then a file picker) and checks what it
 * is handed against the digests in rom_identity.txt.
 *
 * Grow this file only with what is specific to THIS title: a custom
 * presenter (prepare_frame / draw_frame), an SPC player, a pacing rule
 * (keep_pacing_debt), a Mods provider. See SnesDesktopHostGame for the
 * complete list of hooks and what each is for.
 */

#include "host_main.h"
#include "game_rtl.h"
#include "common_rtl.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "snesrecomp_rom_identity.h"  /* generated from rom_identity.txt */

#ifndef __ANDROID__
#define SDL_MAIN_HANDLED 1
#endif
#include "desktop/sdl_compat.h"
#ifdef __ANDROID__
/* SDLActivity loads libmain.so and dlsyms its SDL_main. */
#define main SDL_main
#endif

#ifndef SNES_GAME_VERSION
#define SNES_GAME_VERSION "dev"
#endif

#include "snes/ppu.h"
#include "snes/ws_shadow.h"
#include "snes/interp_bridge.h"
static inline int PW(int a) { return g_ram[a] | (g_ram[a + 1] << 8); }
/* BG1 map in WRAM: 256 entries per row, rows 0x200 bytes apart, 16x16 tiles. */
static WsShadowSource PlokBg1Provider(void *ctx, uint32_t tx, uint32_t ty, uint16_t *entry)
{
    (void)ctx;
    /* world Y is published +512 px (32 rows) so rows above the map stay positive */
    if (tx >= 256 || ty < 32 || ty - 32 >= 63) return kWsShadowMiss;
    uint32_t a = 0x5400 + (ty - 32) * 0x200 + tx * 2;
    *entry = (uint16_t)(g_ram[a] | (g_ram[a + 1] << 8));
    return kWsShadowExact;
}
static int g_wsL, g_wsR;
/* Actor cull window: the sprite builder ($00:A33x flipped / $00:A3B9 normal)
 * emits an actor only when its screen X is in [-64,255]. Widen to live margins. */
typedef struct { uint32_t pc, on, x9, cull; } PlokCullSite;
static const PlokCullSite kCull[] = {
    {0x00A330, 0x00A33D, 0x00A33A, 0x00A314},
    {0x00A3B9, 0x00A3C6, 0x00A3C3, 0x00A3A6},
};
static void PlokCullHook(CpuState *cpu, uint32_t pc)
{
    for (unsigned i = 0; i < sizeof kCull / sizeof kCull[0]; i++) {
        if (kCull[i].pc != pc) continue;
        int x = (int16_t)cpu->A;
        uint32_t t;
        if ((uint16_t)x < 0x100) t = kCull[i].on;
        else if (x >= 0 ? x < 256 + g_wsR + 16 : x >= -(64 + g_wsL + 16)) t = kCull[i].x9;
        else t = kCull[i].cull;
        cpu->_flag_C = (t == kCull[i].x9);
        interp_bridge_pre_opcode_redirect(t);
        return;
    }
}
static void PlokBeginFrame(unsigned n)
{
    static int hooked;
    if (!hooked) {
        hooked = 1;
        for (unsigned i = 0; i < sizeof kCull / sizeof kCull[0]; i++)
            interp_bridge_add_pre_opcode_hook(kCull[i].pc, PlokCullHook);
    }
    (void)n;
    if (g_ppu) {
        int cam = PW(0x6A), lo = PW(0x58), hi = PW(0x5A);
        int play = PW(0x06) == 0x0692 && hi > lo && cam >= lo && cam <= hi && hi - lo < 0x2000;
        int l = play ? cam - lo : 0, r = play ? hi - cam : 0;
        if (getenv("PLOK_X")) { l = r = atoi(getenv("PLOK_X")); }
        if (getenv("PLOK_LOG")) { static int kk; if (!(kk++ % 20) && play) fprintf(stderr, "WS cam=%d lo=%d hi=%d l=%d r=%d eL=%d eR=%d eLR=%d efl=%d h0=%d 6E=%d x0=%d\n", cam, lo, hi, l, r, g_ppu->extraLeftCur, g_ppu->extraRightCur, g_ppu->extraLeftRight, g_ppu->extraFrameLeft, g_ppu->hScroll[0], PW(0x6E), g_ppu->hScroll[0] + 16 * PW(0x6E)); }
        if (getenv("PLOK_LOG2") && play) { static int mn = 999, mx = -999, kk2, cnt[8]; const uint16_t *o = (const uint16_t *)g_ppu->oam; const uint16_t *hi2 = o + 256;
            for (int i = 0; i < 128; i++) { int y = o[2*i] >> 8; if (y >= 224 && y < 240) continue; int x = o[2*i] & 255; int h = (hi2[i >> 3] >> ((i & 7) * 2)) & 3; int sz = h >> 1; if (h & 1) x |= 256; if (x >= 384) x -= 512; (void)sz;
                if (x < mn) mn = x; if (x > mx) mx = x; int b = x < -16 ? 0 : x < 0 ? 1 : x < 240 ? 2 : x < 256 ? 3 : x < 272 ? 4 : 5; cnt[b]++; }
            if (!(kk2++ % 120)) fprintf(stderr, "OAMX min=%d max=%d bins(<-16,<0,mid,<256,<272,>=272)=%d %d %d %d %d %d\n", mn, mx, cnt[0], cnt[1], cnt[2], cnt[3], cnt[4], cnt[5]); }
        PpuSetWidescreenViewAnchor(g_ppu, true);
        PpuSetExtraSideSpace(g_ppu, l, r, 0);
        if (play) {
            int h0 = g_ppu->hScroll[0], v0 = g_ppu->vScroll[0];
            int x0 = h0 + 16 * PW(0x6E);
            /* VRAM ring row r holds map row r + ($70 - 18); ring column c holds map column c + $6E. */
            int y0 = v0 + 16 * ((int)(int16_t)PW(0x70) - 18) + 512;
            if (y0 < 0) y0 = 0;
            WsShadowSetWorld(0, (uint32_t)x0, (uint32_t)y0);
            WsShadowSetScroll(0, (uint32_t)h0, (uint32_t)v0);
            WsShadowSetWorldProvider(0, PlokBg1Provider, NULL, false);
            WsShadowSetBlankTile(0, 0);
            WsShadowFrame(g_ppu);
            PpuSetWidescreenLayerMirror(g_ppu, 0x02);
            PpuSetWidescreenLayerClamp(g_ppu, 0x04);
            /* HUD (BG3): score + health bar pin to the left corner, lives to the right;
             * only those two row bands move, so centred text (stage cards) is untouched. */
            PpuSetWidescreenHudSplit(g_ppu, 46, 120, 170);
            PpuSetWidescreenHudBottomBand(g_ppu, getenv("PLOK_B0") ? atoi(getenv("PLOK_B0")) : 196, getenv("PLOK_B1") ? atoi(getenv("PLOK_B1")) : 218);
            PpuSetWidescreenHudAlwaysVisible(g_ppu, true);
        } else {
            PpuSetWidescreenHudSplit(g_ppu, 0, 0, 0);
            PpuSetWidescreenHudBottomBand(g_ppu, 0, 0);
            PpuSetWidescreenHudAlwaysVisible(g_ppu, false);
            WsShadowReset();
            PpuSetWidescreenLayerClamp(g_ppu, 0x0F); PpuSetWidescreenLayerMirror(g_ppu, 0x00);
        }
        if (g_ppu->renderBuffer) memset(g_ppu->renderBuffer, 0, (size_t)g_ppu->renderPitch * 224);
        g_wsL = g_ppu->extraLeftCur; g_wsR = g_ppu->extraRightCur;
    }
    if (getenv("PLOK_LOG") && g_ppu) { static int kk; if (!(kk++ % 15)) fprintf(stderr,
        "PPU mode=%d sc=%02x %02x %02x %02x h=%d %d %d %d v=%d %d %d %d tm=%02x ts=%02x | 7A=%d 7C=%d 426=%d 428=%d\n",
        g_ppu->bgmode&7, g_ppu->bgXsc[0], g_ppu->bgXsc[1], g_ppu->bgXsc[2], g_ppu->bgXsc[3],
        g_ppu->hScroll[0], g_ppu->hScroll[1], g_ppu->hScroll[2], g_ppu->hScroll[3],
        g_ppu->vScroll[0], g_ppu->vScroll[1], g_ppu->vScroll[2], g_ppu->vScroll[3],
        g_ppu->screenEnabled[0], g_ppu->screenEnabled[1],
        g_ram[0x7a]|(g_ram[0x7b]<<8), g_ram[0x7c]|(g_ram[0x7d]<<8), g_ram[0x426]|(g_ram[0x427]<<8), g_ram[0x428]|(g_ram[0x429]<<8)); }
    { FILE *t = fopen("/tmp/claude-0/pl/tp", "r"); if (t) { int v = 0; if (fscanf(t, "%d", &v) == 1) { g_ram[0x426] = v & 255; g_ram[0x427] = v >> 8; } fclose(t); remove("/tmp/claude-0/pl/tp"); } }
    FILE *f = fopen("/tmp/claude-0/pl/dump", "r");
    if (f) { char nm[64] = "ram"; if (fgets(nm, sizeof nm, f)) nm[strcspn(nm, "\r\n")] = 0; fclose(f);
        remove("/tmp/claude-0/pl/dump");
        char path[160]; snprintf(path, sizeof path, "/tmp/claude-0/pl/%s.bin", nm);
        FILE *o = fopen(path, "wb"); if (o) { fwrite(g_ram, 1, 0x20000, o); fclose(o); }
        snprintf(path, sizeof path, "/tmp/claude-0/pl/%s.vram", nm); o = fopen(path, "wb"); if (o) { fwrite(g_ppu->vram, 2, 0x8000, o); fclose(o); }
        snprintf(path, sizeof path, "/tmp/claude-0/pl/%s.cg", nm); o = fopen(path, "wb"); if (o) { fwrite(g_ppu->cgram, 2, 256, o); fprintf(o, ""); fclose(o); }
        snprintf(path, sizeof path, "/tmp/claude-0/pl/%s.reg", nm); o = fopen(path, "w"); if (o) { fprintf(o, "%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", g_ppu->bgmode, g_ppu->bgXsc[0], g_ppu->bgXsc[1], g_ppu->bgXsc[2], g_ppu->bgXsc[3], g_ppu->bgTileAdr, g_ppu->hScroll[0], g_ppu->hScroll[1], g_ppu->hScroll[2], g_ppu->vScroll[0], g_ppu->vScroll[1], g_ppu->vScroll[2], g_ppu->screenEnabled[0], g_ppu->screenEnabled[1], g_ppu->obsel, g_ppu->cgwsel); fclose(o); }
        snprintf(path, sizeof path, "/tmp/claude-0/pl/%s.oam", nm); o = fopen(path, "wb"); if (o) { fwrite(g_ppu->oam, 2, 0x110, o); fclose(o); } }
}

static void PlokPrepareFrame(int dw, int dh, int *w, int *h)
{
    (void)dw; (void)dh; *h = 224; *w = getenv("PLOK_W") ? atoi(getenv("PLOK_W")) : 256; if (*w > 512) *w = 512;
}
static const SnesDesktopHostGame kGameHost = {
    .display_name        = "Plok",
    .window_title        = "Plok",
    .region              = SNESRECOMP_ROM_REGION,
    .rom_file            = SNESRECOMP_ROM_FILE,
    .expected_sha256_hex = SNESRECOMP_ROM_EXPECTED_SHA256,
    .expected_crc32_hex  = SNESRECOMP_ROM_EXPECTED_CRC32,
    .game_id             = SNESRECOMP_ROM_GAME_ID,
    .build_version       = SNES_GAME_VERSION,
    .game_info           = &kGameInfo,
    .num_players         = 1,
    .begin_sim_frame     = PlokBeginFrame,
    .widescreen_supported = 1, .native_widescreen = 1,
    .prepare_frame = PlokPrepareFrame,
    /* Battery-backed SRAM shows the launcher's SAVES panel. Leave NULL for a
     * title without one. The path is exe-relative. */
    .sram_path           = "saves/save.srm",
};

#ifndef __ANDROID__
#undef main   /* desktop: keep plain main() even if SDL_main.h remapped it */
#endif
int main(int argc, char **argv)
{
    return snesrecomp_desktop_main(&kGameHost, argc, argv);
}
