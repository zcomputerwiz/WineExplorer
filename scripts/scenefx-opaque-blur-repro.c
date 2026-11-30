/* SPDX-License-Identifier: GPL-2.0-or-later OR MIT
 * Copyright 2026 WineExplorer contributors
 *
 * Minimal reproduction: a blurred node below an opaque blur node shows the pixels the scene culled (SceneFX 0.3, wlroots 0.18).
 *
 * Scene (1280x720 headless output):
 *   wall   full-screen opaque rect, white
 *   glass  600x400 at (340,160), translucent blue (alpha 0.3) with backdrop_blur         (the lower blurred node)
 *   upper  320x220 at (480,250), opaque light gray (alpha 1) with backdrop_blur            (the upper blurred node)
 * Expected: the glass node blurs the white wall and tints it: (179,179,255) everywhere inside glass outside upper.
 * Seen (SceneFX 0.3 as vendored in wexcomp 532d0013, Mesa vmwgfx GLES2 in a VirtualBox guest): SceneFX culls the wall under
 *   `upper` (an opaque node occludes what is below it), and glass blurs those undrawn pixels, which hold whatever the buffer held
 *   (black on a fresh buffer; the program first draws PRE frames of a black wall, so every swapchain buffer holds black): a dark
 *   halo around `upper`: (640,215) reads (121,121,255), (640,245) (105,105,255), the glass corner (345,165) (175,175,255).
 *   With scene_node_opaque_region reporting no opaque region for a node with backdrop_blur (wexcomp 061de1e4) all read
 *   (179,179,255). The output has the blur wexcomp uses (4 passes, radius 12, no post effects).
 * Build (against a SceneFX build tree; wlroots-0.18 and its dependencies via pkg-config):
 *   cc -O1 -DWLR_USE_UNSTABLE -I<scenefx>/include scenefx-opaque-blur-repro.c -L<scenefx build> -lscenefx-0.3 \
 *      $(pkg-config --cflags --libs wlroots-0.18 wayland-server pixman-1 libdrm) -lGLESv2 -lEGL -lgbm -lm -o repro
 * Run:  WLR_RENDERER=gles2 WLR_BACKENDS=headless ./repro [PRE]   (a GPU render node is needed: fx_renderer_create takes the
 *   backend's DRM device); the exit status is 0 when the glass reads right.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/backend/headless.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_output.h>
#include <wlr/util/log.h>
#include <drm_fourcc.h>
#include <scenefx/render/fx_renderer/fx_renderer.h>
#include <scenefx/types/fx/blur_data.h>
#include <scenefx/types/wlr_scene.h>

#define W 1280
#define H 720

static unsigned int shot[W * H];

static void frame(struct wlr_renderer *renderer, struct wlr_output *output, struct wlr_scene_output *so, int *px, int x, int y)
{
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_damage_ring_add_whole(&so->damage_ring);   /* draw this frame whole: the scene is the same in every buffer */
	if (!wlr_scene_output_build_state(so, &state, NULL)) { fprintf(stderr, "build_state failed\n"); exit(2); }
	if (px && state.buffer) {
		struct wlr_texture *tex = wlr_texture_from_buffer(renderer, state.buffer);
		if (!tex) { fprintf(stderr, "no texture from the buffer\n"); exit(2); }
		if (!wlr_texture_read_pixels(tex, &(struct wlr_texture_read_pixels_options){
				.data = shot, .format = DRM_FORMAT_ARGB8888, .stride = W * 4, .src_box = { 0, 0, W, H } })) {
			fprintf(stderr, "read_pixels failed\n"); exit(2);
		}
		unsigned int p = shot[y * W + x];
		px[0] = (p >> 16) & 255; px[1] = (p >> 8) & 255; px[2] = p & 255;
		wlr_texture_destroy(tex);
	}
	if (!wlr_output_commit_state(output, &state)) { fprintf(stderr, "commit failed\n"); exit(2); }
	wlr_output_state_finish(&state);
}

int main(int argc, char **argv)
{
	int pre = argc > 1 ? atoi(argv[1]) : 8, px[3] = { -1, -1, -1 }, i;
	struct wl_display *display = wl_display_create();
	struct wlr_backend *backend = wlr_headless_backend_create(wl_display_get_event_loop(display));
	struct wlr_renderer *renderer = fx_renderer_create(backend);
	struct wlr_allocator *allocator = wlr_allocator_autocreate(backend, renderer);
	struct wlr_output *output;
	struct wlr_output_state os;
	struct wlr_scene *scene;
	struct wlr_scene_output *so;
	struct wlr_scene_rect *wall, *glass, *upper;
	/* the Glass node is translucent blue, so that it is visibly drawn (a flat white wall blurs to white): over a white wall it reads
	   about (179,179,255); a halo darkens it */
	float black[4] = { 0, 0, 0, 1 }, white[4] = { 1, 1, 1, 1 }, glass_color[4] = { 0, 0, 1, 0.3f }, gray[4] = { 0.95f, 0.95f, 0.95f, 1 };

	if (!renderer || !allocator) { fprintf(stderr, "no SceneFX renderer or allocator\n"); return 2; }
	wlr_log_init(WLR_ERROR, NULL);
	output = wlr_headless_add_output(backend, W, H);
	wlr_output_init_render(output, allocator, renderer);
	if (!wlr_backend_start(backend)) { fprintf(stderr, "backend start failed\n"); return 2; }
	wlr_output_state_init(&os);
	wlr_output_state_set_enabled(&os, true);
	wlr_output_state_set_custom_mode(&os, W, H, 60000);
	wlr_output_commit_state(output, &os);
	wlr_output_state_finish(&os);

	scene = wlr_scene_create();
	/* the blur wexcomp uses (4 passes, radius 12, no post effects); SceneFX's default blur is smaller and dims */
	wlr_scene_set_blur_data(scene, (struct blur_data){ .num_passes = 4, .radius = 12, .noise = 0, .brightness = 1, .contrast = 1, .saturation = 1 });
	so = wlr_scene_output_create(scene, output);
	wall = wlr_scene_rect_create(&scene->tree, W, H, black);
	glass = wlr_scene_rect_create(&scene->tree, 600, 400, glass_color);
	wlr_scene_node_set_position(&glass->node, 340, 160);
	wlr_scene_rect_set_backdrop_blur(glass, true);
	upper = wlr_scene_rect_create(&scene->tree, 320, 220, gray);
	wlr_scene_node_set_position(&upper->node, 480, 250);
	wlr_scene_rect_set_backdrop_blur(upper, true);
	wlr_scene_node_set_enabled(&glass->node, false);
	wlr_scene_node_set_enabled(&upper->node, false);

	for (i = 0; i < pre; i++) frame(renderer, output, so, NULL, 0, 0);   /* every swapchain buffer holds a black wall */
	wlr_scene_rect_set_color(wall, white);
	wlr_scene_node_set_enabled(&glass->node, true);
	wlr_scene_node_set_enabled(&upper->node, true);
	frame(renderer, output, so, px, 640, 215);
	{
		static const int at[][2] = { { 640, 215 }, { 640, 245 }, { 470, 360 }, { 640, 360 }, { 345, 165 }, { 100, 100 } };
		for (i = 0; i < 6; i++) {
			unsigned int p = shot[at[i][1] * W + at[i][0]];
			printf("%s(%d,%d)=(%u,%u,%u)", i ? " " : "", at[i][0], at[i][1], (p >> 16) & 255, (p >> 8) & 255, p & 255);
		}
		printf("\n");
	}
	printf("after %d black frames, glass pixel (640,215) = (%d,%d,%d): %s\n", pre, px[0], px[1], px[2],
		px[0] >= 170 ? "ok: the glass over the white wall (about 179,179,255)" : "WRONG: darker, the culled pixels show");
	return px[0] >= 170 ? 0 : 1;
}
