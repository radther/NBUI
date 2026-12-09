/*
 * Static software 3D physical-media renderer for the Neo game list.
 *
 * Adapted from the Cartridge shell's extruded support-2D renderer: the
 * artwork's alpha silhouette is extruded backwards, perspective-projected and
 * lit with hard side shading. The same path renders cartridges, discs, UMDs
 * and the generated blank media, with a per-cart depth so discs stay thin.
 * Unlike the carousel renderer this produces one cached surface per selection
 * and is blitted into the list's screen layer, so unselected rows stay behind
 * it and the selected row (layer 4) stays above it.
 */

#include "neo_cart3d.h"
#include "defines.h"
#include "api.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NEO_CART_CAM_Z 4.6f
#define NEO_CART_DEPTH 0.10f
// Scanline samples used to rebuild the artwork silhouette. More rows give the
// extruded sides a smoother outline on rounded shells (PSP UMD, SNES corners)
// while the front face still uses the full-resolution photo.
#define NEO_CART_OUTLINE_ROWS 64

#if (NEO_CART_OUTLINE_ROWS * 2 - 2) > NEO_CART_OUTLINE_MAX
#error "NEO_CART_OUTLINE_ROWS does not fit in NEO_CART_OUTLINE_MAX"
#endif

#define ARGB(a, r, g, b) \
	((uint32_t)(((uint32_t)(a) << 24) | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b)))

typedef struct {
	float x, y, z;
} V3;

typedef struct {
	float x, y;
	float iz;
	float u, v;
} ProjVert;

typedef struct {
	ProjVert v[3];
	SDL_Surface* tex;
	uint32_t color;
	int textured;
} DrawTri;

typedef struct {
	int w, h;
	uint32_t* color;
	float* depth;
} RT;

typedef struct {
	float sy, cy, sp, cp, sr, cr;
} Rot;

static inline float clampf(float v, float lo, float hi) {
	return v < lo ? lo : (v > hi ? hi : v);
}

static inline uint32_t art_alpha(SDL_Surface* art, int x, int y) {
	return ((uint32_t*)art->pixels)[y * (art->pitch / 4) + x] >> 24;
}

// Estimate the plastic shell colour from the outer edge of the support photo.
// This keeps the extruded sides in the same family as the actual cartridge:
// white UMD rims stay white, translucent Pokémon shells keep their colour,
// instead of every cart getting the same charcoal back.
uint32_t Neo_cart3d_shell_from_art(SDL_Surface* art, uint32_t fallback) {
	if (!art || art->w < 8 || art->h < 8) return fallback;

	int top = art->h, bottom = -1;
	for (int y = 0; y < art->h; y++) {
		int lx = -1;
		for (int x = 0; x < art->w; x++) {
			if (art_alpha(art, x, y) > 32) { lx = x; break; }
		}
		if (lx >= 0) {
			if (y < top) top = y;
			bottom = y;
		}
	}
	if (bottom <= top) return fallback;

	int band = MIN(art->w, art->h) / 35;
	if (band < 3) band = 3;
	if (band > 12) band = 12;

	typedef struct { int count, r, g, b; } ShellBin;
	ShellBin* bins = (ShellBin*)calloc(4096, sizeof(ShellBin));
	if (!bins) return fallback;
	uint32_t* pixels = (uint32_t*)art->pixels;
	int stride = art->pitch / 4;

	for (int y = top; y <= bottom; y++) {
		int lx = -1, rx = -1;
		for (int x = 0; x < art->w; x++) {
			if (art_alpha(art, x, y) > 32) {
				if (lx < 0) lx = x;
				rx = x;
			}
		}
		if (lx < 0 || rx - lx < band * 2 + 2) continue;
		int xs[2] = { lx + band, rx - band };
		for (int k = 0; k < 2; k++) {
			uint32_t px = pixels[y * stride + xs[k]];
			int a = (px >> 24) & 0xFF;
			if (a < 200) continue;
			int r = (px >> 16) & 0xFF;
			int g = (px >> 8) & 0xFF;
			int b = px & 0xFF;
			int key = ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4);
			bins[key].count++;
			bins[key].r += r;
			bins[key].g += g;
			bins[key].b += b;
		}
	}

	// The top and bottom bands are usually pure shell as well, and they give
	// narrow carts more samples than the left/right edges alone.
	int rows[2] = { top + band, bottom - band };
	for (int k = 0; k < 2; k++) {
		int y = rows[k];
		if (y < 0 || y >= art->h) continue;
		for (int x = 0; x < art->w; x++) {
			uint32_t px = pixels[y * stride + x];
			int a = (px >> 24) & 0xFF;
			if (a < 200) continue;
			int r = (px >> 16) & 0xFF;
			int g = (px >> 8) & 0xFF;
			int b = px & 0xFF;
			int key = ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4);
			bins[key].count++;
			bins[key].r += r;
			bins[key].g += g;
			bins[key].b += b;
		}
	}

	int best = -1;
	for (int i = 0; i < 4096; i++) {
		if (bins[i].count && (best < 0 || bins[i].count > bins[best].count)) best = i;
	}
	if (best < 0 || bins[best].count < 8) {
		free(bins);
		return fallback;
	}

	int count = bins[best].count;
	// The photo edge is already shaded; lift the base enough that the hard
	// side lighting still reads as the same colour rather than going black.
	int r = (bins[best].r * 3 + count) / (count * 2);
	int g = (bins[best].g * 3 + count) / (count * 2);
	int b = (bins[best].b * 3 + count) / (count * 2);
	free(bins);
	if (r > 255) r = 255;
	if (g > 255) g = 255;
	if (b > 255) b = 255;
	return ARGB(255, r, g, b);
}

void Neo_cart3d_prepare(NeoCart3D* cart, SDL_Surface* art, uint32_t shell) {
	if (!cart) return;
	memset(cart, 0, sizeof(*cart));
	cart->art = art;
	cart->shell = shell;
	cart->depth = NEO_CART_DEPTH;
	if (!art || art->w <= 0 || art->h <= 0) return;
	cart->aspect = (float)art->w / (float)art->h;

	int top = art->h, bottom = -1;
	for (int y = 0; y < art->h; y++) {
		for (int x = 0; x < art->w; x++) {
			if (art_alpha(art, x, y) > 32) {
				if (y < top) top = y;
				if (y > bottom) bottom = y;
				break;
			}
		}
	}
	if (bottom <= top) return;

	float h = 1.0f / (cart->aspect > 0 ? cart->aspect : 1.69f);
	float left[NEO_CART_OUTLINE_ROWS], right[NEO_CART_OUTLINE_ROWS], rows[NEO_CART_OUTLINE_ROWS];
	for (int i = 0; i < NEO_CART_OUTLINE_ROWS; i++) {
		int py = top + (int)lroundf((bottom - top) * (float)i / (NEO_CART_OUTLINE_ROWS - 1));
		int lx = -1, rx = -1;
		for (int x = 0; x < art->w; x++) {
			if (art_alpha(art, x, py) > 32) {
				if (lx < 0) lx = x;
				rx = x;
			}
		}
		if (lx < 0) {
			left[i] = i > 0 ? left[i - 1] : -0.5f;
			right[i] = i > 0 ? right[i - 1] : 0.5f;
		}
		else {
			left[i] = (float)lx / (art->w - 1) - 0.5f;
			right[i] = (float)rx / (art->w - 1) - 0.5f;
		}
		rows[i] = ((float)py / (art->h - 1)) * h - h * 0.5f;
	}

	int n = 0;
	cart->outline_x[n] = left[0];
	cart->outline_y[n++] = rows[0];
	cart->outline_x[n] = right[0];
	cart->outline_y[n++] = rows[0];
	for (int i = 1; i < NEO_CART_OUTLINE_ROWS; i++) {
		cart->outline_x[n] = right[i];
		cart->outline_y[n++] = rows[i];
	}
	cart->outline_x[n] = left[NEO_CART_OUTLINE_ROWS - 1];
	cart->outline_y[n++] = rows[NEO_CART_OUTLINE_ROWS - 1];
	for (int i = NEO_CART_OUTLINE_ROWS - 2; i > 0; i--) {
		cart->outline_x[n] = left[i];
		cart->outline_y[n++] = rows[i];
	}
	cart->outline_count = n;
}

static inline V3 v3_sub(V3 a, V3 b) { return (V3){a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline float v3_dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline V3 v3_norm(V3 v) {
	float l = sqrtf(v3_dot(v, v));
	if (l < 1e-6f) return (V3){0, 0, 1};
	return (V3){v.x / l, v.y / l, v.z / l};
}

static V3 rotate_point(V3 p, const Rot* r) {
	V3 q = p;
	// Pitch first, in the cartridge's local frame. Applying yaw first would
	// turn a pitch into an apparent roll for a yawed cart: the screen-space
	// top and bottom edges would rotate instead of exposing more of them.
	float y = q.y * r->cp - q.z * r->sp;
	float z = q.y * r->sp + q.z * r->cp;
	q.y = y;
	q.z = z;
	float x = q.x * r->cy + q.z * r->sy;
	z = -q.x * r->sy + q.z * r->cy;
	q.x = x;
	q.z = z;
	x = q.x * r->cr - q.y * r->sr;
	y = q.x * r->sr + q.y * r->cr;
	q.x = x;
	q.y = y;
	return q;
}

static ProjVert project(V3 p, const Rot* rot, float cam_z, float focal, float cx, float cy, float u, float v) {
	V3 q = rotate_point(p, rot);
	q.z += cam_z;
	ProjVert out;
	out.x = cx + q.x * focal / q.z;
	out.y = cy + q.y * focal / q.z;
	out.iz = 1.0f / q.z;
	out.u = u;
	out.v = v;
	return out;
}

static uint32_t shade_color(uint32_t color, float shade, float dim) {
	uint32_t r = (uint32_t)clampf(((color >> 16) & 0xFF) * shade * dim, 0, 255);
	uint32_t g = (uint32_t)clampf(((color >> 8) & 0xFF) * shade * dim, 0, 255);
	uint32_t b = (uint32_t)clampf((color & 0xFF) * shade * dim, 0, 255);
	uint32_t a = (color >> 24) & 0xFF;
	return ARGB(a, r, g, b);
}

static inline uint32_t texel(SDL_Surface* tex, int x, int y) {
	uint32_t* pixels = (uint32_t*)tex->pixels;
	return pixels[y * (tex->pitch / 4) + x];
}

static inline uint32_t sample_tex(SDL_Surface* tex, float u, float v) {
	u = clampf(u, 0.0f, 1.0f);
	v = clampf(v, 0.0f, 1.0f);
	float fx = u * (tex->w - 1);
	float fy = v * (tex->h - 1);
	int x0 = (int)fx;
	int y0 = (int)fy;
	int x1 = x0 + 1 < tex->w ? x0 + 1 : x0;
	int y1 = y0 + 1 < tex->h ? y0 + 1 : y0;
	int tx = (int)((fx - x0) * 256.0f);
	int ty = (int)((fy - y0) * 256.0f);
	uint32_t c00 = texel(tex, x0, y0);
	uint32_t c10 = texel(tex, x1, y0);
	uint32_t c01 = texel(tex, x0, y1);
	uint32_t c11 = texel(tex, x1, y1);
	int w00 = ((256 - tx) * (256 - ty)) >> 8;
	int w10 = (tx * (256 - ty)) >> 8;
	int w01 = ((256 - tx) * ty) >> 8;
	int w11 = (tx * ty) >> 8;
	uint32_t r = (((c00 >> 16) & 0xFF) * w00 + ((c10 >> 16) & 0xFF) * w10 + ((c01 >> 16) & 0xFF) * w01 + ((c11 >> 16) & 0xFF) * w11) >> 8;
	uint32_t g = (((c00 >> 8) & 0xFF) * w00 + ((c10 >> 8) & 0xFF) * w10 + ((c01 >> 8) & 0xFF) * w01 + ((c11 >> 8) & 0xFF) * w11) >> 8;
	uint32_t b = ((c00 & 0xFF) * w00 + (c10 & 0xFF) * w10 + (c01 & 0xFF) * w01 + (c11 & 0xFF) * w11) >> 8;
	uint32_t a = ((c00 >> 24) * w00 + (c10 >> 24) * w10 + (c01 >> 24) * w01 + (c11 >> 24) * w11) >> 8;
	return ARGB(a, r, g, b);
}

static void raster_tri(const RT* rt, const DrawTri* tri) {
	const ProjVert* v0 = &tri->v[0];
	const ProjVert* v1 = &tri->v[1];
	const ProjVert* v2 = &tri->v[2];
	float minx = fminf(v0->x, fminf(v1->x, v2->x));
	float maxx = fmaxf(v0->x, fmaxf(v1->x, v2->x));
	float miny = fminf(v0->y, fminf(v1->y, v2->y));
	float maxy = fmaxf(v0->y, fmaxf(v1->y, v2->y));
	int x0 = (int)floorf(minx);
	int x1 = (int)ceilf(maxx);
	int y0 = (int)floorf(miny);
	int y1 = (int)ceilf(maxy);
	if (x1 < 0 || y1 < 0 || x0 >= rt->w || y0 >= rt->h) return;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 >= rt->w) x1 = rt->w - 1;
	if (y1 >= rt->h) y1 = rt->h - 1;

	float area = (v1->x - v0->x) * (v2->y - v0->y) - (v1->y - v0->y) * (v2->x - v0->x);
	if (fabsf(area) < 1e-7f) return;
	float inv_area = 1.0f / area;

	uint32_t base = tri->color;
	int tr = (base >> 16) & 0xFF;
	int tg = (base >> 8) & 0xFF;
	int tb = base & 0xFF;
	int textured = tri->tex != NULL;
	uint32_t solid = textured ? 0 : ARGB(255, tr, tg, tb);

	float a0x = (v1->y - v2->y) * inv_area;
	float a0y = (v2->x - v1->x) * inv_area;
	float a1x = (v2->y - v0->y) * inv_area;
	float a1y = (v0->x - v2->x) * inv_area;
	float c0 = (v1->x * v2->y - v1->y * v2->x) * inv_area;
	float c1 = (v2->x * v0->y - v2->y * v0->x) * inv_area;

	float iz0 = v0->iz, iz1 = v1->iz, iz2 = v2->iz;
	float dizx = a0x * (iz0 - iz2) + a1x * (iz1 - iz2);
	float u0 = v0->u, u1 = v1->u, u2 = v2->u;
	float vv0 = v0->v, vv1 = v1->v, vv2 = v2->v;
	float du_dx = a0x * (u0 - u2) + a1x * (u1 - u2);
	float dv_dx = a0x * (vv0 - vv2) + a1x * (vv1 - vv2);

	float row_c0 = c0 + (y0 + 0.5f) * a0y;
	float row_c1 = c1 + (y0 + 0.5f) * a1y;
	for (int y = y0; y <= y1; y++) {
		float px = x0 + 0.5f;
		float w0 = row_c0 + px * a0x;
		float w1 = row_c1 + px * a1x;
		float iz = iz2 + w0 * (iz0 - iz2) + w1 * (iz1 - iz2);
		float u = u2 + w0 * (u0 - u2) + w1 * (u1 - u2);
		float v = vv2 + w0 * (vv0 - vv2) + w1 * (vv1 - vv2);
		int index = y * rt->w + x0;

		for (int x = x0; x <= x1; x++) {
			if (w0 >= -0.0005f && w1 >= -0.0005f && w0 + w1 <= 1.0005f && iz > rt->depth[index]) {
				if (!textured) {
					rt->color[index] = solid;
					rt->depth[index] = iz;
				}
				else {
					uint32_t tex = sample_tex(tri->tex, u, v);
					uint32_t alpha = tex >> 24;
					if (alpha) {
						uint32_t sr = (((tex >> 16) & 0xFF) * tr + 127) / 255;
						uint32_t sg = (((tex >> 8) & 0xFF) * tg + 127) / 255;
						uint32_t sb = ((tex & 0xFF) * tb + 127) / 255;
						if (alpha == 255) {
							rt->color[index] = ARGB(255, sr, sg, sb);
						}
						else {
							uint32_t inv = 255 - alpha;
							uint32_t* dst = &rt->color[index];
							uint32_t da = ((*dst >> 24) & 0xFF) * inv / 255;
							uint32_t outa = alpha + da;
							if (outa > 255) outa = 255;
							*dst = ARGB(outa,
								sr + (((*dst >> 16) & 0xFF) * inv + 127) / 255,
								sg + (((*dst >> 8) & 0xFF) * inv + 127) / 255,
								sb + ((*dst & 0xFF) * inv + 127) / 255);
						}
						rt->depth[index] = iz;
					}
				}
			}
			w0 += a0x;
			w1 += a1x;
			iz += dizx;
			u += du_dx;
			v += dv_dx;
			index++;
		}
		row_c0 += a0y;
		row_c1 += a1y;
	}
}

static void add_flat_tri(DrawTri* tris, int* count, ProjVert a, ProjVert b, ProjVert c, uint32_t color) {
	DrawTri* t = &tris[(*count)++];
	t->v[0] = a;
	t->v[1] = b;
	t->v[2] = c;
	t->tex = NULL;
	t->color = color;
}

static void add_overlay_tri(DrawTri* tris, int* count, ProjVert a, ProjVert b, ProjVert c, uint32_t color) {
	// The seam band is a 2D cover pass, like the Cartridge GPU renderer. A
	// closest-depth value lets it paint over the photo's alpha edge.
	a.iz = b.iz = c.iz = 1.0e9f;
	add_flat_tri(tris, count, a, b, c, color);
}

static SDL_Surface* downsample_rgba(const RT* rt, float scale) {
	int w = (int)ceilf((float)rt->w / scale);
	int h = (int)ceilf((float)rt->h / scale);
	if (w < 1) w = 1;
	if (h < 1) h = 1;
	SDL_Surface* out = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!out) return NULL;
	SDL_FillRect(out, NULL, 0);
	uint32_t* dst = (uint32_t*)out->pixels;
	int dpitch = out->pitch / 4;

	for (int y = 0; y < h; y++) {
		float fy = ((y + 0.5f) * scale) - 0.5f;
		int iy = (int)floorf(fy);
		float ty = fy - iy;
		int iy0 = iy < 0 ? 0 : (iy >= rt->h ? rt->h - 1 : iy);
		int iy1 = iy + 1 < 0 ? 0 : (iy + 1 >= rt->h ? rt->h - 1 : iy + 1);
		for (int x = 0; x < w; x++) {
			float fx = ((x + 0.5f) * scale) - 0.5f;
			int ix = (int)floorf(fx);
			float tx = fx - ix;
			int ix0 = ix < 0 ? 0 : (ix >= rt->w ? rt->w - 1 : ix);
			int ix1 = ix + 1 < 0 ? 0 : (ix + 1 >= rt->w ? rt->w - 1 : ix + 1);

			uint32_t c00 = rt->color[iy0 * rt->w + ix0];
			uint32_t c10 = rt->color[iy0 * rt->w + ix1];
			uint32_t c01 = rt->color[iy1 * rt->w + ix0];
			uint32_t c11 = rt->color[iy1 * rt->w + ix1];
			uint32_t colors[4] = {c00, c10, c01, c11};
			float weights[4] = {
				(1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty
			};
			float alpha_weight = 0;
			float r = 0, g = 0, b = 0;
			for (int i = 0; i < 4; i++) {
				uint32_t c = colors[i];
				float a = (float)((c >> 24) & 0xFF) / 255.0f;
				float aw = weights[i] * a;
				alpha_weight += aw;
				r += ((c >> 16) & 0xFF) * aw;
				g += ((c >> 8) & 0xFF) * aw;
				b += (c & 0xFF) * aw;
			}
			uint32_t out_a = (uint32_t)clampf(alpha_weight * 255.0f + 0.5f, 0, 255);
			if (out_a == 0) {
				dst[y * dpitch + x] = 0;
				continue;
			}
			uint32_t out_r = (uint32_t)clampf(r / alpha_weight + 0.5f, 0, 255);
			uint32_t out_g = (uint32_t)clampf(g / alpha_weight + 0.5f, 0, 255);
			uint32_t out_b = (uint32_t)clampf(b / alpha_weight + 0.5f, 0, 255);
			dst[y * dpitch + x] = ARGB(out_a, out_r, out_g, out_b);
		}
	}
	return out;
}

SDL_Surface* Neo_cart3d_render(const NeoCart3D* cart, const NeoCart3DPlacement* placement) {
	if (!cart || !cart->art || !placement) return NULL;
	float aspect = cart->aspect > 0 ? cart->aspect : 1.69f;
	float h = 1.0f / aspect;

	const float* ox = cart->outline_x;
	const float* oy = cart->outline_y;
	int n = cart->outline_count;
	float fallback_x[4] = {-0.5f, 0.5f, 0.5f, -0.5f};
	float fallback_y[4] = {-h * 0.5f, -h * 0.5f, h * 0.5f, h * 0.5f};
	if (n < 4) {
		ox = fallback_x;
		oy = fallback_y;
		n = 4;
	}

	float scale = 1.0f;
	float wp = (float)placement->width * scale;
	float hp = wp / aspect;
	float ss = placement->pixel_scale > 0 ? placement->pixel_scale : 1.0f;
	int bw = (int)ceilf(wp * ss * 1.08f) + 16;
	int bh = (int)ceilf(hp * ss * 1.20f) + 16;
	if (bw < 16) bw = 16;
	if (bh < 16) bh = 16;
	if (bw > 1800) bw = 1800;
	if (bh > 1400) bh = 1400;

	RT rt;
	rt.w = bw;
	rt.h = bh;
	rt.color = calloc((size_t)bw * bh, sizeof(uint32_t));
	rt.depth = calloc((size_t)bw * bh, sizeof(float));
	if (!rt.color || !rt.depth) {
		free(rt.color);
		free(rt.depth);
		return NULL;
	}

	float cam_z = NEO_CART_CAM_Z;
	float focal = wp * ss * cam_z;
	float cx = bw * 0.5f;
	float cy = bh * 0.5f;

	Rot rot;
	rot.sy = sinf(placement->yaw);
	rot.cy = cosf(placement->yaw);
	rot.sp = sinf(placement->pitch);
	rot.cp = cosf(placement->pitch);
	rot.sr = sinf(placement->roll);
	rot.cr = cosf(placement->roll);

	float dim = clampf(placement->dim <= 0 ? 1.0f : placement->dim, 0.0f, 1.0f);
	V3 light = v3_norm((V3){-0.35f, -0.55f, -0.76f});
	uint32_t shell = cart->shell;

	int max_tris = n * 8 + 8;
	DrawTri* tris = malloc(sizeof(DrawTri) * (size_t)max_tris);
	if (!tris) {
		free(rt.color);
		free(rt.depth);
		return NULL;
	}
	int tri_count = 0;

	float depth = cart->depth > 0 ? cart->depth : NEO_CART_DEPTH;
	ProjVert back_pts[NEO_CART_OUTLINE_MAX];
	for (int i = 0; i < n; i++) {
		back_pts[i] = project((V3){ox[i], oy[i], depth}, &rot, cam_z, focal, cx, cy, 0, 0);
	}

	ProjVert front_pts[NEO_CART_OUTLINE_MAX];
	for (int i = 0; i < n; i++) {
		front_pts[i] = project((V3){ox[i], oy[i], 0}, &rot, cam_z, focal, cx, cy, 0, 0);
	}
	for (int i = 0; i < n; i++) {
		int j = (i + 1) % n;
		V3 a = {ox[i], oy[i], 0};
		V3 b = {ox[j], oy[j], 0};
		V3 edge = v3_sub(b, a);
		V3 normal = rotate_point(v3_norm((V3){edge.y, -edge.x, 0}), &rot);
		float lambert = v3_dot(normal, light);
		if (lambert < 0) lambert = 0;
		uint32_t side = shade_color(shell, 0.66f + 0.34f * lambert, dim);
		add_flat_tri(tris, &tri_count, front_pts[i], front_pts[j], back_pts[j], side);
		add_flat_tri(tris, &tri_count, front_pts[i], back_pts[j], back_pts[i], side);
	}

	ProjVert rim_outer[NEO_CART_OUTLINE_MAX];
	{
		float rim_z = -0.002f;
		ProjVert rim_inner[NEO_CART_OUTLINE_MAX];
		const float inset = 0.965f;
		uint32_t rim_color = shade_color(shell, 0.98f, dim);
		for (int i = 0; i < n; i++) {
			rim_outer[i] = project((V3){ox[i], oy[i], rim_z}, &rot, cam_z, focal, cx, cy, 0, 0);
			rim_inner[i] = project((V3){ox[i] * inset, oy[i] * inset, rim_z}, &rot, cam_z, focal, cx, cy, 0, 0);
		}
		ProjVert face_center = project((V3){0, 0, rim_z}, &rot, cam_z, focal, cx, cy, 0, 0);
		uint32_t face_color = shade_color(shell, 0.94f, dim);
		for (int i = 0; i < n; i++) {
			int j = (i + 1) % n;
			add_flat_tri(tris, &tri_count, face_center, rim_outer[i], rim_outer[j], face_color);
		}
		for (int i = 0; i < n; i++) {
			int j = (i + 1) % n;
			add_flat_tri(tris, &tri_count, rim_outer[i], rim_outer[j], rim_inner[j], rim_color);
			add_flat_tri(tris, &tri_count, rim_outer[i], rim_inner[j], rim_inner[i], rim_color);
		}
	}

	{
		float z = -0.004f;
		float hw = 0.5f;
		float hh = h * 0.5f;
		ProjVert tl = project((V3){-hw, -hh, z}, &rot, cam_z, focal, cx, cy, 0, 0);
		ProjVert tr = project((V3){hw, -hh, z}, &rot, cam_z, focal, cx, cy, 1, 0);
		ProjVert br = project((V3){hw, hh, z}, &rot, cam_z, focal, cx, cy, 1, 1);
		ProjVert bl = project((V3){-hw, hh, z}, &rot, cam_z, focal, cx, cy, 0, 1);
		uint32_t tint = ARGB(255, (uint32_t)(255 * dim), (uint32_t)(255 * dim), (uint32_t)(255 * dim));
		DrawTri* t = &tris[tri_count++];
		t->v[0] = tl;
		t->v[1] = tr;
		t->v[2] = br;
		t->tex = cart->art;
		t->color = tint;
		t = &tris[tri_count++];
		t->v[0] = tl;
		t->v[1] = br;
		t->v[2] = bl;
		t->tex = cart->art;
		t->color = tint;
	}

	// Cover the thin transparent fringe where the support-2D photo meets the
	// extruded shell. Without this the light background shows through the
	// antialiased front edge at grazing angles.
	{
		float ccx = 0, ccy = 0;
		for (int i = 0; i < n; i++) {
			ccx += rim_outer[i].x;
			ccy += rim_outer[i].y;
		}
		ccx /= n;
		ccy /= n;
		uint32_t seam = shade_color(shell, 0.82f, dim);
		float band_in = 0.8f * ss;
		float band_out = 1.6f * ss;
		for (int i = 0; i < n; i++) {
			int j = (i + 1) % n;
			float ax = rim_outer[i].x - ccx;
			float ay = rim_outer[i].y - ccy;
			float bx = rim_outer[j].x - ccx;
			float by = rim_outer[j].y - ccy;
			float al = sqrtf(ax * ax + ay * ay);
			float bl = sqrtf(bx * bx + by * by);
			if (al < 1e-4f) al = 1;
			if (bl < 1e-4f) bl = 1;
			ax /= al; ay /= al;
			bx /= bl; by /= bl;

			ProjVert ai = rim_outer[i];
			ai.x -= ax * band_in;
			ai.y -= ay * band_in;
			ProjVert ao = rim_outer[i];
			ao.x += ax * band_out;
			ao.y += ay * band_out;
			ProjVert bi = rim_outer[j];
			bi.x -= bx * band_in;
			bi.y -= by * band_in;
			ProjVert bo = rim_outer[j];
			bo.x += bx * band_out;
			bo.y += by * band_out;

			add_overlay_tri(tris, &tri_count, ai, ao, bo, seam);
			add_overlay_tri(tris, &tri_count, ai, bo, bi, seam);
		}
	}

	for (int i = 0; i < tri_count; i++) raster_tri(&rt, &tris[i]);
	free(tris);

	SDL_Surface* result = downsample_rgba(&rt, ss);
	free(rt.color);
	free(rt.depth);
	return result;
}

///////////////////////////////////////
// GPU path

#define NEO_GPU_MAX_VERTS (NEO_CART_OUTLINE_MAX * 24)


static SDL_Color gpu_shade(uint32_t shell, float shade, float dim) {
	uint32_t r = (uint32_t)clampf(((shell >> 16) & 0xFF) * shade * dim, 0, 255);
	uint32_t g = (uint32_t)clampf(((shell >> 8) & 0xFF) * shade * dim, 0, 255);
	uint32_t b = (uint32_t)clampf((shell & 0xFF) * shade * dim, 0, 255);
	return (SDL_Color){ r, g, b, 255 };
}

static SDL_Texture* gpu_white_texture(void) {
	static SDL_Texture* texture = NULL;
	if (!texture) {
		SDL_Surface* white = SDL_CreateRGBSurfaceWithFormat(0, 1, 1, 32, SDL_PIXELFORMAT_ARGB8888);
		if (white) {
			SDL_FillRect(white, NULL, 0xFFFFFFFF);
			texture = PLAT_createTextureFromSurface(white);
			SDL_FreeSurface(white);
		}
	}
	return texture;
}

static inline SDL_Vertex gpu_vertex(ProjVert p, SDL_Color color) {
	SDL_Vertex out;
	out.position.x = p.x;
	out.position.y = p.y;
	out.color = color;
	out.tex_coord.x = p.u;
	out.tex_coord.y = p.v;
	return out;
}

static inline void gpu_push(SDL_Vertex* vertices, int* count, SDL_Vertex a, SDL_Vertex b, SDL_Vertex c) {
	vertices[(*count)++] = a;
	vertices[(*count)++] = b;
	vertices[(*count)++] = c;
}

static void gpu_geometry(SDL_Texture* texture, const SDL_Vertex* vertices, int count, int layer) {
	if (layer < 0) PLAT_drawGeometryOnScreen(texture, vertices, count);
	else PLAT_drawGeometryOnLayer(texture, vertices, count, layer);
}

void Neo_cart3d_draw_gpu(const NeoCart3D* cart, SDL_Texture* art_texture,
		int cx, int cy, int width, float yaw, float pitch, float roll, float dim,
		int layer) {
	if (!cart || width <= 0) return;
	float aspect = cart->aspect > 0 ? cart->aspect : 1.69f;
	if (aspect < 0.5f) aspect = 0.5f;
	float h = 1.0f / aspect;

	const float* ox = cart->outline_x;
	const float* oy = cart->outline_y;
	int n = cart->outline_count;
	float fallback_x[4] = { -0.5f, 0.5f, 0.5f, -0.5f };
	float fallback_y[4] = { -h * 0.5f, -h * 0.5f, h * 0.5f, h * 0.5f };
	if (n < 4) {
		ox = fallback_x;
		oy = fallback_y;
		n = 4;
	}

	float focal = (float)width * NEO_CART_CAM_Z;
	dim = clampf(dim <= 0 ? 1.0f : dim, 0.0f, 1.0f);

	Rot rot;
	rot.sy = sinf(yaw);
	rot.cy = cosf(yaw);
	rot.sp = sinf(pitch);
	rot.cp = cosf(pitch);
	rot.sr = sinf(roll);
	rot.cr = cosf(roll);

	V3 light = v3_norm((V3){ -0.35f, -0.55f, -0.76f });
	uint32_t shell = cart->shell;

	ProjVert front[NEO_CART_OUTLINE_MAX];
	ProjVert back[NEO_CART_OUTLINE_MAX];
	ProjVert rim_outer[NEO_CART_OUTLINE_MAX];
	ProjVert rim_inner[NEO_CART_OUTLINE_MAX];
	float depth = cart->depth > 0 ? cart->depth : NEO_CART_DEPTH;
	for (int i = 0; i < n; i++) {
		front[i] = project((V3){ ox[i], oy[i], 0 }, &rot, NEO_CART_CAM_Z, focal, cx, cy, 0, 0);
		back[i] = project((V3){ ox[i], oy[i], depth }, &rot, NEO_CART_CAM_Z, focal, cx, cy, 0, 0);
		rim_outer[i] = project((V3){ ox[i], oy[i], -0.002f }, &rot, NEO_CART_CAM_Z, focal, cx, cy, 0, 0);
		rim_inner[i] = project((V3){ ox[i] * 0.965f, oy[i] * 0.965f, -0.002f }, &rot, NEO_CART_CAM_Z, focal, cx, cy, 0, 0);
	}

	static SDL_Vertex flat[NEO_GPU_MAX_VERTS];
	int fv = 0;
	for (int i = 0; i < n; i++) {
		int j = (i + 1) % n;
		V3 a = { ox[i], oy[i], 0 };
		V3 b = { ox[j], oy[j], 0 };
		V3 edge = v3_sub(b, a);
		V3 normal = rotate_point(v3_norm((V3){ edge.y, -edge.x, 0 }), &rot);
		float lambert = v3_dot(normal, light);
		if (lambert < 0) lambert = 0;
		SDL_Color side = gpu_shade(shell, 0.66f + 0.34f * lambert, dim);
		SDL_Vertex f0 = gpu_vertex(front[i], side);
		SDL_Vertex f1 = gpu_vertex(front[j], side);
		SDL_Vertex b0 = gpu_vertex(back[i], side);
		SDL_Vertex b1 = gpu_vertex(back[j], side);
		gpu_push(flat, &fv, f0, f1, b1);
		gpu_push(flat, &fv, f0, b1, b0);
	}

	SDL_Color face = gpu_shade(shell, 0.94f, dim);
	ProjVert face_center = project((V3){ 0, 0, -0.002f }, &rot, NEO_CART_CAM_Z, focal, cx, cy, 0, 0);
	SDL_Vertex fc = gpu_vertex(face_center, face);
	for (int i = 0; i < n; i++) {
		int j = (i + 1) % n;
		gpu_push(flat, &fv, fc, gpu_vertex(rim_outer[i], face), gpu_vertex(rim_outer[j], face));
	}

	SDL_Color rim = gpu_shade(shell, 0.98f, dim);
	for (int i = 0; i < n; i++) {
		int j = (i + 1) % n;
		SDL_Vertex o0 = gpu_vertex(rim_outer[i], rim);
		SDL_Vertex o1 = gpu_vertex(rim_outer[j], rim);
		SDL_Vertex i0 = gpu_vertex(rim_inner[i], rim);
		SDL_Vertex i1 = gpu_vertex(rim_inner[j], rim);
		gpu_push(flat, &fv, o0, o1, i1);
		gpu_push(flat, &fv, o0, i1, i0);
	}
	gpu_geometry(gpu_white_texture(), flat, fv, layer);

	// A support-2D photo is only meaningful from the front. During the
	// selection spin the back-facing half shows the shell instead of a
	// mirrored label.
	V3 face_normal = rotate_point((V3){ 0, 0, -1 }, &rot);
	int show_photo = face_normal.z < 0.0f;

	if (art_texture && show_photo) {
		float z = -0.004f;
		float hw = 0.5f;
		float hh = h * 0.5f;
		SDL_Color tint = { 255, 255, 255, 255 };
		ProjVert tl = project((V3){ -hw, -hh, z }, &rot, NEO_CART_CAM_Z, focal, cx, cy, 0, 0);
		ProjVert tr = project((V3){ hw, -hh, z }, &rot, NEO_CART_CAM_Z, focal, cx, cy, 1, 0);
		ProjVert br = project((V3){ hw, hh, z }, &rot, NEO_CART_CAM_Z, focal, cx, cy, 1, 1);
		ProjVert bl = project((V3){ -hw, hh, z }, &rot, NEO_CART_CAM_Z, focal, cx, cy, 0, 1);
		SDL_Vertex photo[6] = {
			gpu_vertex(tl, tint), gpu_vertex(tr, tint), gpu_vertex(br, tint),
			gpu_vertex(tl, tint), gpu_vertex(br, tint), gpu_vertex(bl, tint),
		};
		gpu_geometry(art_texture, photo, 6, layer);

		float ccx = 0, ccy = 0;
		for (int i = 0; i < n; i++) {
			ccx += rim_outer[i].x;
			ccy += rim_outer[i].y;
		}
		ccx /= n;
		ccy /= n;
		SDL_Color seam = gpu_shade(shell, 0.82f, dim);
		fv = 0;
		for (int i = 0; i < n; i++) {
			int j = (i + 1) % n;
			float ax = rim_outer[i].x - ccx;
			float ay = rim_outer[i].y - ccy;
			float bx = rim_outer[j].x - ccx;
			float by = rim_outer[j].y - ccy;
			float al = sqrtf(ax * ax + ay * ay);
			float bl = sqrtf(bx * bx + by * by);
			if (al < 1e-4f) al = 1;
			if (bl < 1e-4f) bl = 1;
			ax /= al; ay /= al;
			bx /= bl; by /= bl;
			ProjVert ai = rim_outer[i]; ai.x -= ax * 0.5f; ai.y -= ay * 0.5f;
			ProjVert ao = rim_outer[i]; ao.x += ax * 0.9f; ao.y += ay * 0.9f;
			ProjVert bi = rim_outer[j]; bi.x -= bx * 0.5f; bi.y -= by * 0.5f;
			ProjVert bo = rim_outer[j]; bo.x += bx * 0.9f; bo.y += by * 0.9f;
			SDL_Vertex v0 = gpu_vertex(ai, seam), v1 = gpu_vertex(ao, seam);
			SDL_Vertex v2 = gpu_vertex(bi, seam), v3 = gpu_vertex(bo, seam);
			gpu_push(flat, &fv, v0, v1, v3);
			gpu_push(flat, &fv, v0, v3, v2);
		}
		gpu_geometry(gpu_white_texture(), flat, fv, layer);
	}
}
