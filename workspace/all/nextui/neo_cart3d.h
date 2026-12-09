#ifndef __NEO_CART3D_H__
#define __NEO_CART3D_H__

#include "sdl.h"
#include <stdint.h>

#define NEO_CART_OUTLINE_MAX 128

typedef struct {
	SDL_Surface* art;      // ARGB8888 artwork, owned by the caller
	float aspect;
	float depth;           // extrusion depth; discs are thinner than cartridges
	int outline_count;
	float outline_x[NEO_CART_OUTLINE_MAX];
	float outline_y[NEO_CART_OUTLINE_MAX];
	uint32_t shell;
} NeoCart3D;

typedef struct {
	int x;
	int y;
	int width;             // target on-screen width in px
	float yaw;
	float pitch;
	float roll;
	float dim;
	float pixel_scale;
} NeoCart3DPlacement;

// Build the extrusion silhouette from the artwork's alpha channel.
void Neo_cart3d_prepare(NeoCart3D* cart, SDL_Surface* art, uint32_t shell);

// Estimate a shell colour from the opaque edge of the artwork. Used so the
// extruded sides match white discs and coloured cartridges.
uint32_t Neo_cart3d_shell_from_art(SDL_Surface* art, uint32_t fallback);

// Render one static 3D physical-media object into a new transparent ARGB8888
// surface. The artwork silhouette supplies the outline; the media family
// supplies the extrusion depth. The caller owns and frees the result.
SDL_Surface* Neo_cart3d_render(const NeoCart3D* cart, const NeoCart3DPlacement* placement);

// GPU path: draw the extruded silhouette straight into a render layer. The
// photo is a texture created from the original ARGB artwork.
void Neo_cart3d_draw_gpu(const NeoCart3D* cart, SDL_Texture* art_texture,
	int cx, int cy, int width, float yaw, float pitch, float roll, float dim,
	int layer); // layer < 0 draws directly to the default framebuffer

#endif
