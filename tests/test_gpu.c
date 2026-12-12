/*
 * The GPU backend against raster.c: where both must agree exactly
 * (coverage of whole-pixel geometry, depth, texture orientation, clears,
 * points, lines and bitmaps, copies, reading back), and within a tolerance
 * on a random scene (edges and filtering may round differently) and on
 * OpenGL's points and lines, logic ops and stipples; the levels LOD biases
 * and ranges pick, exactly; antialiased triangles, auxiliary color buffers,
 * and a surface going to software at an index mask the GPU can't do. Skipped
 * without OpenGL, unless BLUE_TEST_GPU=1.
 */
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../src/gpu.h"
#include "../src/raster.h"
#include "../src/surface.h"
#include "test.h"

#define W 64
#define H 48

static uint32_t cpu_color[W * H], gpu_color[W * H];
static float cpu_depth[W * H];

static struct raster_state plain(void)
{
	struct raster_state s;
	memset(&s, 0, sizeof s);
	s.z_func = RASTER_Z_NONE;
	s.blend = RASTER_BLEND_PREMULTIPLY;
	s.width = 1;
	s.clip_right = W;
	s.clip_bottom = H;
	return s;
}

static struct raster_vertex vertex(float x, float y, float z, float r, float g, float b)
{
	struct raster_vertex v;
	memset(&v, 0, sizeof v);
	v.x = x;
	v.y = y;
	v.z = z;
	v.invw = 1;
	v.color[0][0] = r;
	v.color[0][1] = g;
	v.color[0][2] = b;
	v.color[0][3] = 1;
	for (int k = 0; k < 3; k++)
		v.color[2][k] = 1;              /* (kd) */
	return v;
}

/* A texture drawn as RAVE draws it (raster_rave_stages()) */
static void texture(struct raster_state *s, const struct raster_texture *tx, unsigned ops, bool bilinear)
{
	s->unit[0].texture = tx;
	s->unit[0].min_filter = bilinear ? RASTER_LINEAR_MIPMAP_NEAREST : RASTER_NEAREST_MIPMAP_NEAREST;
	s->unit[0].mag_filter = bilinear ? RASTER_LINEAR : RASTER_NEAREST;
	raster_rave_stages(s, ops);
}

static struct raster_cmd clear_cmd(uint32_t argb, float z)
{
	struct raster_cmd c;
	memset(&c, 0, sizeof c);
	c.kind = RASTER_CMD_CLEAR;
	c.rect[2] = W;
	c.rect[3] = H;
	c.clear_color = c.clear_depth = true;
	c.argb = argb;
	c.z = z;
	return c;
}

static struct raster_cmd tri_cmd(unsigned state, struct raster_vertex a, struct raster_vertex b, struct raster_vertex c,
				 bool textured)
{
	struct raster_cmd cmd;
	memset(&cmd, 0, sizeof cmd);
	cmd.kind = RASTER_CMD_TRIANGLE;
	cmd.state = state;
	cmd.textured = textured;
	cmd.v[0] = a;
	cmd.v[1] = b;
	cmd.v[2] = c;
	return cmd;
}

/* The commands drawn by raster.c into cpu_color */
static void draw_cpu(const struct raster_state *states, const struct raster_cmd *cmds, unsigned n)
{
	struct raster_target t = { W, H, cpu_color, cpu_depth, NULL, { NULL } };
	raster_run(&t, states, cmds, n);
}

/* ... and by the GPU, into gpu_color */
static void draw_gpu(struct gpu *g, const struct raster_state *states, const struct raster_cmd *cmds, unsigned n)
{
	struct gpu_target *t = gpu_target_new(g, W, H);
	CHECK(t != NULL);
	gpu_start(g, t, states, cmds, n);
	CHECK(gpu_read(g, t, gpu_color));
	gpu_target_free(g, t);
}

static unsigned channel_diff(uint32_t a, uint32_t b)
{
	unsigned worst = 0;
	for (int sh = 0; sh < 32; sh += 8) {
		int d = (int)(a >> sh & 255) - (int)(b >> sh & 255);
		unsigned ad = (unsigned)(d < 0 ? -d : d);
		worst = ad > worst ? ad : worst;
	}
	return worst;
}

/* Pixels differing by more than `tolerance` in some channel */
static unsigned differing(unsigned tolerance)
{
	unsigned n = 0;
	for (unsigned k = 0; k < W * H; k++)
		n += channel_diff(cpu_color[k], gpu_color[k]) > tolerance;
	return n;
}

static void both(struct gpu *g, const struct raster_state *states, const struct raster_cmd *cmds, unsigned n)
{
	draw_cpu(states, cmds, n);
	draw_gpu(g, states, cmds, n);
}

/*
 * Triangles reaching past the target's edges (as clipped OpenGL triangles
 * do, within the guard band) are interpolated as raster.c does, wherever
 * the GPU cuts them
 */
static void test_past_edges(struct gpu *g)
{
	static const float far[][2] = { { -96, 84 }, { -40, 60 }, { 20, -50 }, { 200, 90 } };
	struct raster_state s[1] = { plain() };
	for (unsigned k = 0; k < sizeof far / sizeof far[0]; k++) {
		struct raster_vertex a = vertex(175.06f, 84, 0.25f, 0.85f, 0.49f, 0.48f);
		struct raster_vertex b = vertex(32, 21.3f, 0.75f, 0.1f, 0.3f, 0.1f);
		struct raster_vertex c = vertex(far[k][0], far[k][1], 0.5f, 0.57f, 0.58f, 0.57f);
		struct raster_cmd cmds[2] = { clear_cmd(0, 1), tri_cmd(0, a, b, c, false) };
		both(g, s, cmds, 2);
		CHECK(differing(2) <= 2);
	}
}

/* Two triangles sharing an edge cover each pixel of their square exactly once */
static void test_coverage(struct gpu *g)
{
	struct raster_state s[1] = { plain() };
	s[0].blend = RASTER_BLEND_FACTORS;
	s[0].blend_src = RASTER_F_ONE;
	s[0].blend_dst = RASTER_F_ONE;
	float one = 1.0f / 255;
	struct raster_vertex a = vertex(2, 3, 0, one, 0, 0), b = vertex(12, 3, 0, one, 0, 0);
	struct raster_vertex c = vertex(12, 13, 0, one, 0, 0), d = vertex(2, 13, 0, one, 0, 0);
	struct raster_cmd cmds[3] = { clear_cmd(0, 1), tri_cmd(0, a, b, c, false), tri_cmd(0, a, c, d, false) };
	draw_gpu(g, s, cmds, 3);
	unsigned wrong = 0;
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			wrong += (gpu_color[y * W + x] >> 16 & 255) != (x >= 2 && x < 12 && y >= 3 && y < 13);
	CHECK_EQ(wrong, 0);
}

/* The nearer triangle wins whichever is drawn first, in both depth modes */
static void test_depth(struct gpu *g)
{
	for (int perspective = 0; perspective < 2; perspective++)
		for (int order = 0; order < 2; order++) {
			struct raster_state s[1] = { plain() };
			s[0].z_func = RASTER_Z_LT;
			s[0].z_write = true;
			s[0].perspective_z = perspective;
			struct raster_vertex n0 = vertex(0, 0, 0.2f, 0, 1, 0), n1 = vertex(40, 0, 0.2f, 0, 1, 0);
			struct raster_vertex n2 = vertex(0, 40, 0.2f, 0, 1, 0);
			struct raster_vertex f0 = vertex(0, 0, 0.8f, 1, 0, 0), f1 = vertex(40, 0, 0.8f, 1, 0, 0);
			struct raster_vertex f2 = vertex(0, 40, 0.8f, 1, 0, 0);
			/* (in perspective z, nearer is a larger 1/w) */
			n0.invw = n1.invw = n2.invw = perspective ? 2.0f : 1;
			f0.invw = f1.invw = f2.invw = perspective ? 0.5f : 1;
			struct raster_cmd near = tri_cmd(0, n0, n1, n2, false), far = tri_cmd(0, f0, f1, f2, false);
			struct raster_cmd cmds[3] = { clear_cmd(0, raster_far(&s[0])), order ? far : near,
						      order ? near : far };
			draw_gpu(g, s, cmds, 3);
			CHECK_EQ(gpu_color[5 * W + 5], 0xFF00FF00u);
			CHECK_EQ(gpu_color[45 * W + 60], 0);
		}
}

/* Texel row k is at v = k / height, column j at u = j / width (nearest, no mipmaps) */
static void test_texture(struct gpu *g)
{
	static uint32_t texels[4] = { 0xFF000011u, 0xFF000022u, 0xFF000033u, 0xFF000044u };
	struct raster_texture tx = { .levels = 1, .width = { 2 }, .height = { 2 }, .texels = { texels } };
	struct raster_state s[1] = { plain() };
	texture(&s[0], &tx, 0, false);
	struct raster_vertex v[4] = { vertex(0, 0, 0, 1, 1, 1), vertex(8, 0, 0, 1, 1, 1), vertex(8, 8, 0, 1, 1, 1),
				      vertex(0, 8, 0, 1, 1, 1) };
	v[1].tex[0][0] = v[2].tex[0][0] = 1;
	v[2].tex[0][1] = v[3].tex[0][1] = 1;
	struct raster_cmd cmds[3] = { clear_cmd(0, 1), tri_cmd(0, v[0], v[1], v[2], true),
				      tri_cmd(0, v[0], v[2], v[3], true) };
	draw_gpu(g, s, cmds, 3);
	CHECK_EQ(gpu_color[1 * W + 1], texels[0]);
	CHECK_EQ(gpu_color[1 * W + 6], texels[1]);
	CHECK_EQ(gpu_color[6 * W + 1], texels[2]);
	CHECK_EQ(gpu_color[6 * W + 6], texels[3]);
	gpu_texture_free(g, &tx);
	CHECK_EQ(tx.gpu, 0);
}

/* Clears of a rectangle within a clip; points, lines and bitmaps: pixel for pixel as raster.c */
static void test_exact(struct gpu *g)
{
	static uint32_t texels[5 * 3];
	for (unsigned k = 0; k < 5 * 3; k++)
		texels[k] = k % 4 ? 0xFF000000u | k * 0x110F07u : 0;    /* (some clear) */
	struct raster_texture image = { .levels = 1, .width = { 5 }, .height = { 3 }, .texels = { texels } };
	struct raster_state s[3] = { plain(), plain(), plain() };
	s[1].clip_top = 10;
	s[1].clip_bottom = 30;
	s[2].width = 3;
	s[2].z_func = RASTER_Z_LE;
	s[2].z_write = true;
	struct raster_cmd cmds[7];
	cmds[0] = clear_cmd(0xFF102030u, 1);
	cmds[1] = clear_cmd(0xFF405060u, 0.5f);
	cmds[1].state = 1;
	cmds[1].rect[0] = 5;
	cmds[1].rect[1] = 2;
	cmds[1].rect[2] = 40;
	cmds[1].rect[3] = 45;
	memset(&cmds[2], 0, 5 * sizeof cmds[2]);
	cmds[2].kind = RASTER_CMD_POINT;
	cmds[2].state = 2;
	cmds[2].v[0] = vertex(20.3f, 5.6f, 0.4f, 0, 1, 0);
	cmds[3].kind = RASTER_CMD_POINT;
	cmds[3].v[0] = vertex(50.5f, 40.5f, 0, 1, 1, 0);
	cmds[4].kind = RASTER_CMD_LINE;
	cmds[4].v[0] = vertex(3.2f, 44.1f, 0, 1, 0, 0);
	cmds[4].v[1] = vertex(60.7f, 20.4f, 0, 1, 0, 0);
	cmds[5].kind = RASTER_CMD_LINE;
	cmds[5].state = 2;
	cmds[5].v[0] = vertex(10, 10, 0.3f, 0, 0, 1);
	cmds[5].v[1] = vertex(10.5f, 35, 0.3f, 0, 0, 1);
	cmds[6].kind = RASTER_CMD_BITMAP;
	cmds[6].image = &image;
	cmds[6].v[0] = vertex(30.6f, 32.2f, 0, 0, 0, 0);
	both(g, s, cmds, 7);
	CHECK_EQ(differing(0), 0);
	gpu_texture_free(g, &image);
}

/* One target's color and depth copied into another */
static void test_copy(struct gpu *g)
{
	struct raster_state s[1] = { plain() };
	s[0].z_func = RASTER_Z_LT;
	s[0].z_write = true;
	struct raster_cmd first[2] = { clear_cmd(0xFF000000u, 1),
				       tri_cmd(0, vertex(0, 0, 0.5f, 1, 0, 0), vertex(W, 0, 0.5f, 1, 0, 0),
					       vertex(0, H, 0.5f, 1, 0, 0), false) };
	/* (then a far triangle over all of it: only the half the copied depth leaves shows) */
	struct raster_cmd second[1] = { tri_cmd(0, vertex(-1, -1, 0.7f, 0, 0, 1), vertex(3 * W, -1, 0.7f, 0, 0, 1),
						vertex(-1, 3 * H, 0.7f, 0, 0, 1), false) };
	struct gpu_target *a = gpu_target_new(g, W, H), *b = gpu_target_new(g, W, H);
	CHECK(a && b);
	gpu_start(g, a, s, first, 2);
	gpu_copy(g, b, a);
	gpu_start(g, b, s, second, 1);
	CHECK(gpu_read(g, b, gpu_color));
	CHECK_EQ(gpu_color[2 * W + 2], 0xFFFF0000u);
	CHECK_EQ(gpu_color[(H - 2) * W + W - 2], 0xFF0000FFu);
	gpu_target_free(g, a);
	gpu_target_free(g, b);
}

static uint64_t rng = 88172645463325252ull;

static float frand(float lo, float hi)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return lo + (hi - lo) * (float)(rng >> 40) / (float)(1 << 24);
}

/*
 * test_raster.c's random scene (blend modes, fog, filtering, texture ops,
 * clips, clears, lines), in several batches as rave.c draws them: alike
 * but for pixels at triangle edges and filtering's rounding.
 */
static void test_random(struct gpu *g)
{
	enum { STATES = 6, CMDS = 400 };
	static uint32_t texels[16 * 16];
	for (unsigned k = 0; k < 16 * 16; k++)
		texels[k] = 0xFF000000u | (uint32_t)(k * 2654435761u >> 8);
	struct raster_texture tx = { .levels = 1, .width = { 16 }, .height = { 16 }, .texels = { texels } };
	struct raster_state states[STATES];
	for (int k = 0; k < STATES; k++) {
		states[k] = plain();
		states[k].z_func = k % 3 ? RASTER_Z_LT : RASTER_Z_LE;
		states[k].z_write = k != 4;
		states[k].blend = (unsigned)k % 3;
		states[k].blend_src = RASTER_F_SRC_ALPHA;
		states[k].blend_dst = RASTER_F_ONE_MINUS_SRC_ALPHA;
		texture(&states[k], &tx, k & 1 ? RASTER_TEX_MODULATE : 0, k & 2);
		states[k].fog_mode = k == 5 ? RASTER_FOG_LINEAR : RASTER_FOG_NONE;
		states[k].fog_start = 0.5f;
		states[k].fog_end = 3;
		states[k].fog_color[1] = 0.25f;
		if (k == 3)
			states[k].clip_top = 10;
	}
	static struct raster_cmd cmds[CMDS];
	memset(cmds, 0, sizeof cmds);
	for (int k = 0; k < CMDS; k++) {
		struct raster_cmd *c = &cmds[k];
		c->kind = k % 97 == 0 ? RASTER_CMD_CLEAR : k % 31 == 0 ? RASTER_CMD_LINE : RASTER_CMD_TRIANGLE;
		c->state = (unsigned)k % STATES;
		c->textured = k & 1;
		for (int v = 0; v < 3; v++) {
			c->v[v] = vertex(frand(-10, W + 10), frand(-10, H + 10), frand(0, 1), frand(0, 1), frand(0, 1),
					 frand(0, 1));
			c->v[v].color[0][3] = frand(0, 1);
			c->v[v].invw = frand(0.3f, 2);
			c->v[v].tex[0][0] = frand(-1, 2) * c->v[v].invw;
			c->v[v].tex[0][1] = frand(-1, 2) * c->v[v].invw;
		}
		c->rect[0] = 5;
		c->rect[1] = 7;
		c->rect[2] = 40;
		c->rect[3] = 30;
		c->clear_color = true;
		c->clear_depth = k & 2;
		c->argb = 0xFF102030u;
		c->z = 1;
	}
	struct raster_target cpu = { W, H, cpu_color, cpu_depth, NULL, { NULL } };
	raster_clear(&cpu, 0, 0, W, H, true, 0xFF000000u, true, 1);
	draw_cpu(states, cmds, CMDS);
	struct gpu_target *t = gpu_target_new(g, W, H);
	struct raster_cmd start = clear_cmd(0xFF000000u, 1);
	struct raster_state any = plain();
	gpu_start(g, t, &any, &start, 1);
	for (unsigned k = 0; k < CMDS; k += 128)
		gpu_start(g, t, states, cmds + k, CMDS - k < 128 ? CMDS - k : 128);
	CHECK(gpu_read(g, t, gpu_color));
	gpu_target_free(g, t);
	unsigned off3 = differing(3), off32 = differing(32);
	if (getenv("BLUE_GPU_DEBUG"))
		printf("gpu: random scene: %u of %u pixels off by more than 3, %u by more than 32\n", off3, W * H,
		       off32);
	CHECK(off3 <= W * H * 4 / 100);
	CHECK(off32 <= W * H * 2 / 100);
	gpu_texture_free(g, &tx);
}

/*
 * ATI's multitexturing: a second texture modulating the first, at the
 * coordinates in ks: exactly as raster.c with an even second texture, and
 * within filtering's rounding with an uneven one.
 */
static void test_multitexture(struct gpu *g)
{
	static uint32_t base[4] = { 0xFF0000CCu, 0xFF00CC00u, 0xFFCC0000u, 0xFFCCCCCCu };
	static uint32_t even[4] = { 0xFF808080u, 0xFF808080u, 0xFF808080u, 0xFF808080u };
	static uint32_t uneven[4 * 4];
	for (unsigned k = 0; k < 16; k++)
		uneven[k] = 0xFF000000u | (k * 16 + 15) * 0x010101u;
	struct raster_texture tx = { .levels = 1, .width = { 2 }, .height = { 2 }, .texels = { base } };
	struct raster_texture lm = { .levels = 1, .width = { 2 }, .height = { 2 }, .texels = { even } };
	struct raster_texture lm2 = { .levels = 1, .width = { 4 }, .height = { 4 }, .texels = { uneven } };
	for (int pass = 0; pass < 2; pass++) {
		struct raster_state s[1] = { plain() };
		s[0].unit[1].texture = pass ? &lm2 : &lm;
		s[0].unit[1].min_filter = RASTER_LINEAR_MIPMAP_NEAREST;
		s[0].unit[1].mag_filter = RASTER_LINEAR;
		s[0].unit[1].clamp_s = s[0].unit[1].clamp_t = s[0].unit[1].projective = true;
		texture(&s[0], &tx, 0, false);
		struct raster_vertex v[4] = { vertex(0, 0, 0, 1, 1, 1), vertex(40, 0, 0, 1, 1, 1),
					      vertex(40, 40, 0, 1, 1, 1), vertex(0, 40, 0, 1, 1, 1) };
		for (int k = 0; k < 4; k++) {
			v[k].invw = v[k].tex[1][2] = pass ? 0.5f + 0.25f * (float)k : 1;  /* (perspective: within tolerance) */
			v[k].tex[0][0] = v[k].tex[1][0] = (k == 1 || k == 2 ? 1.0f : 0.0f) * v[k].invw;
			v[k].tex[0][1] = v[k].tex[1][1] = (k >= 2 ? 1.0f : 0.0f) * v[k].invw;
		}
		struct raster_cmd cmds[3] = { clear_cmd(0, 1), tri_cmd(0, v[0], v[1], v[2], true),
					      tri_cmd(0, v[0], v[2], v[3], true) };
		both(g, s, cmds, 3);
		if (pass) {
			CHECK(differing(3) <= 40);          /* (edges, bilinear rounding) */
		} else {
			CHECK_EQ(differing(1), 0);
			for (int k = 0; k < W * H && getenv("BLUE_GPU_DEBUG"); k++)
				if (channel_diff(cpu_color[k], gpu_color[k]) > 1)
					printf("gpu: multitexture (%d,%d): %08x against %08x\n", k % W, k / W, gpu_color[k],
					       cpu_color[k]);
			CHECK_EQ(cpu_color[3 * W + 3], 0xFF000066u);    /* 0xCC times 0x80 / 0xFF */
		}
	}
	gpu_texture_free(g, &tx);
	gpu_texture_free(g, &lm);
	gpu_texture_free(g, &lm2);
}

/* Every blend factor as source and destination (some drivers refuse some) */
static void test_blend_factors(struct gpu *g)
{
	struct raster_cmd cmds[1 + 11 * 11];
	struct raster_state states[11 * 11];
	cmds[0] = clear_cmd(0x80402010u, 1);
	for (unsigned k = 0; k < 11 * 11; k++) {
		states[k] = plain();
		states[k].blend = RASTER_BLEND_FACTORS;
		states[k].blend_src = k / 11;
		states[k].blend_dst = k % 11;
		struct raster_vertex v = vertex((float)(k % 11) * 5, (float)(k / 11) * 4, 0, 0.6f, 0.4f, 0.2f);
		v.color[0][3] = 0.4f;
		struct raster_vertex v1 = v, v2 = v;
		v1.x += 5;
		v2.y += 4;
		cmds[1 + k] = tri_cmd(k, v, v1, v2, false);
	}
	draw_cpu(states, cmds, 1 + 11 * 11);
	draw_gpu(g, states, cmds, 1 + 11 * 11);
	CHECK(!gpu_failed(g));
	CHECK(differing(2) <= W * H / 50);
}

/*
 * What OpenGL and Glide add, each as an 8 x 8 square side by side: the
 * stages' operations and arguments, blend equations and the constant
 * color, no blending, color masks (in drawing and clears), the fog
 * coordinate, fragments without alpha drawn; then a projective unit and a
 * texture magnified and minified with different filters. As raster.c, but
 * for a unit in the last place.
 */
static void test_pipeline(struct gpu *g)
{
	enum { N = 15 };
	static uint32_t texel = 0x80402010u, big[16 * 16];
	for (unsigned k = 0; k < 16 * 16; k++)          /* (red across, green down: a texel's neighbors 16 apart) */
		big[k] = 0xFF000080u | (k % 16 * 16) << 16 | (k / 16 * 16) << 8;
	struct raster_texture tx = { .levels = 1, .width = { 1 }, .height = { 1 }, .texels = { &texel } };
	struct raster_texture bx = { .levels = 1, .width = { 16 }, .height = { 16 }, .texels = { big } };
	const unsigned T = RASTER_TEXTURE0, C0 = RASTER_COLOR0, C1 = RASTER_COLOR0 + 1, K = RASTER_CONSTANT,
		       P = RASTER_PREVIOUS, A = RASTER_ALPHA, I = RASTER_INVERT;
	static const uint8_t ops[7][8] = {      /* rgb: op, args; a: op, args */
		{ RASTER_OP_MODULATE, T, C0, 0, RASTER_OP_MODULATE, T, C0, 0 },
		{ RASTER_OP_ADD, T, C0, 0, RASTER_OP_MODULATE, T, C0, 0 },
		{ RASTER_OP_INTERPOLATE, K, C0, T, RASTER_OP_MODULATE, T, C0, 0 },
		{ RASTER_OP_SUBTRACT, C0, T, 0, RASTER_OP_REPLACE, C0, 0, 0 },
		{ RASTER_OP_ADD_SIGNED, T, C0, 0, RASTER_OP_REPLACE, T | I, 0, 0 },
		{ RASTER_OP_MODULATE, T, C0 | A | I, 0, RASTER_OP_REPLACE, K, 0, 0 },
		{ RASTER_OP_INTERPOLATE, P, C1, C0 | A, RASTER_OP_ADD, P, C1, 0 },
	};
	struct raster_state s[N];
	struct raster_cmd cmds[1 + 2 * N + 1];
	cmds[0] = clear_cmd(0x80604020u, 1);
	for (unsigned k = 0; k < N; k++) {
		s[k] = plain();
		s[k].blend = RASTER_BLEND_NONE;
		struct raster_vertex v = vertex((float)(k % 8) * 8, (float)(k / 8) * 8, 0.5f, 0.75f, 0.5f, 0.125f);
		v.color[0][3] = k < 7 ? 0.75f : 0.25f;
		const float c1[4] = { 0.1f, 0.2f, 0.3f, 0.4f };
		memcpy(v.color[1], c1, sizeof c1);
		if (k < 7) {
			s[k].unit[0].texture = &tx;
			s[k].stages = k == 6 ? 2 : 1;
			struct raster_stage *st = &s[k].stage[s[k].stages - 1];
			st->op[0] = ops[k][0];
			st->op[1] = ops[k][4];
			for (int n = 0; n < 3; n++) {
				st->arg[0][n] = ops[k][1 + n];
				st->arg[1][n] = ops[k][5 + n];
			}
			st->clamp[0] = st->clamp[1] = true;
			st->shift[0] = k == 4;
			const float constant[4] = { 0.6f, 0.9f, 0.5f, 0.25f };
			memcpy(st->constant, constant, sizeof constant);
			if (k == 6) {
				s[k].stage[0].arg[0][0] = s[k].stage[0].arg[1][0] = T;
				s[k].stage[0].clamp[0] = s[k].stage[0].clamp[1] = true;
			}
		} else if (k < 12) {
			static const unsigned eq[5] = { RASTER_EQ_SUBTRACT, RASTER_EQ_REVERSE_SUBTRACT, RASTER_EQ_MIN,
							RASTER_EQ_MAX, RASTER_EQ_ADD };
			s[k].blend = RASTER_BLEND_FACTORS;
			s[k].blend_src = k == 11 ? RASTER_F_CONSTANT_COLOR : RASTER_F_ONE;
			s[k].blend_dst = k == 11 ? RASTER_F_ONE_MINUS_CONSTANT_ALPHA : RASTER_F_ONE;
			s[k].blend_eq = eq[k - 7];
			const float constant[4] = { 0.5f, 0.25f, 1, 0 };
			memcpy(s[k].blend_color, constant, sizeof constant);
		} else if (k == 12) {
			s[k].color_keep = 0xFF00FF00u;
		} else if (k == 13) {
			s[k].fog_mode = RASTER_FOG_LINEAR;
			s[k].fog_coord = true;
			s[k].fog_end = 10;
			s[k].fog_color[1] = 1;
			v.invw = 0.5f;
			v.fog = 5 * v.invw;
		} else {
			s[k].all_fragments = true;
			s[k].z_func = RASTER_Z_LT;
			s[k].z_write = true;
			v.color[0][3] = 0;
		}
		struct raster_vertex q[4] = { v, v, v, v };
		q[1].x = q[2].x = v.x + 8;
		q[2].y = q[3].y = v.y + 8;
		cmds[1 + 2 * k] = tri_cmd(k, q[0], q[1], q[2], true);
		cmds[2 + 2 * k] = tri_cmd(k, q[0], q[2], q[3], true);
	}
	cmds[1 + 2 * N] = clear_cmd(0x11223344u, 1);
	cmds[1 + 2 * N].state = 12;
	cmds[1 + 2 * N].rect[0] = 40;
	cmds[1 + 2 * N].rect[1] = 20;
	cmds[1 + 2 * N].clear_depth = false;
	draw_cpu(s, cmds, 2 + 2 * N);
	draw_gpu(g, s, cmds, 2 + 2 * N);
	CHECK(!gpu_failed(g));
	for (int k = 0; k < W * H && getenv("BLUE_GPU_DEBUG"); k++)
		if (channel_diff(cpu_color[k], gpu_color[k]) > 1)
			printf("gpu: pipeline (%d,%d): %08x against %08x\n", k % W, k / W, gpu_color[k], cpu_color[k]);
	CHECK_EQ(differing(1), 0);
	CHECK_EQ(cpu_color[45 * W + 60], 0x80224044u);

	/*
	 * A projective unit (q / w across the square, nearest texels: exact), and
	 * a texture minified (linear) and magnified (nearest). The square's
	 * texels are moved 0.856 of one across and down, so that no pixel's
	 * center is on a texel's edge (where the division's rounding would
	 * decide: AMD's radeonsi rounds otherwise at 14 of them); each pixel is
	 * at least a thousandth of a texel from one.
	 */
	struct raster_state p[2] = { plain(), plain() };
	p[0].unit[0].texture = p[1].unit[0].texture = &bx;
	p[0].unit[0].projective = true;
	p[1].unit[0].min_filter = RASTER_LINEAR;
	p[0].stages = p[1].stages = 1;
	p[0].stage[0].arg[0][0] = p[0].stage[0].arg[1][0] = T;
	p[1].stage[0] = p[0].stage[0];
	struct raster_vertex v[4] = { vertex(0, 0, 0, 1, 1, 1), vertex(32, 0, 0, 1, 1, 1), vertex(32, 32, 0, 1, 1, 1),
				      vertex(0, 32, 0, 1, 1, 1) };
	for (int k = 0; k < 4; k++) {
		float q = 1 + (float)k * 0.5f;
		v[k].tex[0][0] = ((k == 1 || k == 2 ? 1.0f : 0.0f) + 0.0535f) * q;
		v[k].tex[0][1] = ((k >= 2 ? 1.0f : 0.0f) + 0.0535f) * q;
		v[k].tex[0][2] = q;
	}
	struct raster_vertex m[3] = { vertex(40, 0, 0, 1, 1, 1), vertex(46, 0, 0, 1, 1, 1), vertex(40, 6, 0, 1, 1, 1) };
	m[1].tex[0][0] = m[2].tex[0][1] = 4;    /* (4 texels a pixel: linear, as raster.c sees it per triangle) */
	struct raster_vertex z[3] = { vertex(40, 20, 0, 1, 1, 1), vertex(60, 20, 0, 1, 1, 1),
				      vertex(40, 40, 0, 1, 1, 1) };
	z[1].tex[0][0] = z[2].tex[0][1] = 0.45f;   /* (2.8 pixels a texel: no pixel center on a texel's edge) */
	struct raster_cmd more[5] = { clear_cmd(0xFF000000u, 1), tri_cmd(0, v[0], v[1], v[2], true),
				      tri_cmd(0, v[0], v[2], v[3], true), tri_cmd(1, m[0], m[1], m[2], true),
				      tri_cmd(1, z[0], z[1], z[2], true) };
	both(g, p, more, 5);
	if (getenv("BLUE_GPU_DEBUG"))
		printf("gpu: projective and filtered: %u pixels off by more than 1, %u by more than 20\n", differing(1),
		       differing(20));
	for (int k = 0; k < W * H && getenv("BLUE_GPU_DEBUG"); k++)
		if (channel_diff(cpu_color[k], gpu_color[k]) > 1)
			printf("gpu: (%d,%d): %08x against %08x\n", k % W, k / W, gpu_color[k], cpu_color[k]);
	CHECK(differing(3) <= 8);               /* (texel edges under perspective, filtering's rounding) */
	CHECK_EQ(differing(20), 0);             /* (none a texel off) */
	gpu_texture_free(g, &tx);
	gpu_texture_free(g, &bx);
}

/*
 * OpenGL's points and lines (each fragment raster.c's: the same pixels, their
 * values within rounding), aliased, wide, smooth, stippled, textured; logic
 * ops; the polygon stipple
 */
static void test_gl(struct gpu *g)
{
	static uint32_t texels[4 * 4];
	for (unsigned k = 0; k < 16; k++)
		texels[k] = 0xFF000000u | (k % 4 * 64) << 16 | (k / 4 * 64) << 8 | 0x40;
	struct raster_texture tx = { .levels = 1, .width = { 4 }, .height = { 4 }, .texels = { texels } };
	enum { N = 9 };
	struct raster_state s[N];
	for (unsigned k = 0; k < N; k++) {
		s[k] = plain();
		s[k].blend = RASTER_BLEND_NONE;
		s[k].all_fragments = true;
		s[k].gl_points = true;
	}
	s[1].width = 3;                                 /* wide */
	s[2].width = 2.5f;                              /* smooth, blended */
	s[2].smooth = true;
	s[2].blend = RASTER_BLEND_FACTORS;
	s[2].blend_src = RASTER_F_SRC_ALPHA;
	s[2].blend_dst = RASTER_F_ONE_MINUS_SRC_ALPHA;
	s[3] = s[2];
	s[3].width = 6.5f;
	s[4].line_stippled = true;                      /* stippled */
	s[4].line_stipple = 0x0F33;
	s[4].line_stipple_factor = 2;
	s[5].width = 4;                                 /* textured (nearest: magnified) */
	s[5].unit[0].texture = &tx;
	s[5].stages = 1;
	s[5].stage[0].arg[0][0] = s[5].stage[0].arg[1][0] = RASTER_TEXTURE0;
	s[6] = s[5];
	s[6].width = 1;
	s[7].blend = RASTER_BLEND_LOGIC;                /* XOR */
	s[7].logic_op = RASTER_LOGIC_XOR;
	s[8].polygon_stippled = true;                   /* stippled polygons */
	for (int k = 0; k < 32; k++)
		s[8].polygon_stipple[k] = 0x0F0F0F0Fu << (k % 4) | (uint32_t)k;
	struct raster_cmd c[16];
	memset(c, 0, sizeof c);
	c[0] = clear_cmd(0xFF203040u, 1);
	struct raster_vertex v[2] = { vertex(2.3f, 3.4f, 0, 1, 0.5f, 0.25f), vertex(40.6f, 12.7f, 0, 0.2f, 1, 0.6f) };
	unsigned n = 1;
	for (unsigned k = 0; k < 7; k++, n++) {
		c[n].kind = k == 3 ? RASTER_CMD_POINT : RASTER_CMD_LINE;
		c[n].state = k;
		c[n].textured = k >= 5;
		c[n].v[0] = v[0];
		c[n].v[1] = v[1];
		c[n].stipple = 5;
		for (int j = 0; j < 2; j++) {
			c[n].v[j].x += k * 0.7f + (k == 3 ? 40 : 0);
			c[n].v[j].y += 5 * k;
			c[n].v[j].tex[0][0] = j ? 1 : 0.1f;
			c[n].v[j].tex[0][1] = j ? 0.3f : 0.9f;
			c[n].v[j].tex[0][2] = 1;
		}
	}
	c[n++] = tri_cmd(7, vertex(30.3f, 2.2f, 0, 0.5f, 0.25f, 0.75f), vertex(62.6f, 4.4f, 0, 0.5f, 0.25f, 0.75f),
			 vertex(50.2f, 40.7f, 0, 0.5f, 0.25f, 0.75f), false);
	c[n++] = tri_cmd(8, vertex(2.3f, 40.2f, 0, 1, 1, 0), vertex(60.6f, 46.4f, 0, 0, 1, 1),
			 vertex(20.2f, 20.7f, 0, 1, 0, 1), false);
	both(g, s, c, n);
	if (getenv("BLUE_GPU_DEBUG"))
		printf("gpu: OpenGL's points and lines: %u pixels off by more than 1, %u by more than 3\n", differing(1),
		       differing(3));
	CHECK_EQ(differing(3), 0);
	CHECK(differing(1) <= 8);
	unsigned drawn = 0;
	for (unsigned k = 0; k < W * H; k++)
		drawn += cpu_color[k] != 0xFF203040u;
	CHECK(drawn > 400);
}

/*
 * Antialiased triangles (OpenGL's polygon smoothing): coverage counted by
 * the same samples, so the same pixels but for a sample on an edge that
 * rounds the other way: blended, textured, fogged, stippled, depth tested
 * and with values carried past a triangle's edges
 */
static void test_aa(struct gpu *g)
{
	static uint32_t texels[4 * 4];
	for (unsigned k = 0; k < 16; k++)
		texels[k] = 0xFF000000u | (k % 4 * 64) << 16 | (k / 4 * 64) << 8 | 0x40;
	struct raster_texture tx = { .levels = 1, .width = { 4 }, .height = { 4 }, .texels = { texels } };
	enum { N = 5 };
	struct raster_state s[N];
	for (unsigned k = 0; k < N; k++) {
		s[k] = plain();
		s[k].smooth = true;
		s[k].blend = RASTER_BLEND_FACTORS;
		s[k].blend_src = RASTER_F_SRC_ALPHA;
		s[k].blend_dst = RASTER_F_ONE_MINUS_SRC_ALPHA;
		s[k].all_fragments = true;
	}
	s[1].blend_src = RASTER_F_SRC_ALPHA_SATURATE;           /* (the usual: with the target's alpha) */
	s[1].blend_dst = RASTER_F_ONE;
	s[2].unit[0].texture = &tx;                             /* textured, fogged */
	s[2].stages = 1;
	s[2].stage[0].arg[0][0] = s[2].stage[0].arg[1][0] = RASTER_TEXTURE0;
	s[2].fog_mode = RASTER_FOG_LINEAR;
	s[2].fog_start = 0.5f;
	s[2].fog_end = 3;
	s[2].fog_color[1] = 0.5f;
	s[3].z_func = RASTER_Z_LT;                              /* depth tested, stippled */
	s[3].z_write = true;
	s[3].polygon_stippled = true;
	for (int k = 0; k < 32; k++)
		s[3].polygon_stipple[k] = 0xF0F0F0F0u >> (k % 3);
	s[4].z_func = RASTER_Z_LT;
	s[4].z_write = true;
	s[4].perspective_z = true;
	struct raster_cmd c[10];
	memset(c, 0, sizeof c);
	c[0] = clear_cmd(0xFF203040u, 1);
	unsigned n = 1;
	c[n++] = tri_cmd(0, vertex(3.3f, 4.6f, 0, 1, 0.5f, 0.25f), vertex(30.2f, 9.9f, 0, 0.2f, 1, 0.6f),
			 vertex(12.7f, 28.1f, 0, 0.3f, 0.2f, 1), false);
	c[n++] = tri_cmd(1, vertex(34, 3, 0, 1, 1, 0), vertex(60.5f, 5.25f, 0, 0, 1, 1), vertex(40.1f, 20.7f, 0, 1, 0, 1),
			 false);
	struct raster_vertex t[3] = { vertex(2.2f, 30.3f, 0, 1, 1, 1), vertex(27.4f, 33.1f, 0, 1, 1, 1),
				      vertex(10.5f, 46.4f, 0, 1, 1, 1) };
	t[0].tex[0][0] = 0;
	t[0].tex[0][1] = 0;
	t[1].tex[0][0] = 1;
	t[2].tex[0][1] = 1;
	for (int k = 0; k < 3; k++) {
		t[k].tex[0][2] = 1;
		t[k].fog = 0.5f * (float)(k + 1);
	}
	c[n++] = tri_cmd(2, t[0], t[1], t[2], true);
	c[n++] = tri_cmd(3, vertex(32.5f, 22.1f, 0.5f, 0.2f, 0.9f, 0.3f), vertex(62.5f, 25.4f, 0.5f, 0.2f, 0.9f, 0.3f),
			 vertex(45.3f, 47.7f, 0.5f, 0.2f, 0.9f, 0.3f), false);
	/* (a nearer one over it, in z past 0 to 1 at its corners as extrapolated) */
	c[n++] = tri_cmd(3, vertex(40.2f, 26.4f, 0.1f, 1, 0.1f, 0.1f), vertex(60.1f, 27.2f, 0.9f, 1, 0.1f, 0.1f),
			 vertex(50.6f, 40.3f, 0.1f, 1, 0.1f, 0.1f), false);
	/* (a sliver, a triangle past the target's edge) */
	c[n++] = tri_cmd(0, vertex(1.5f, 1.5f, 0, 1, 1, 1), vertex(60.5f, 3.2f, 0, 1, 1, 1),
			 vertex(1.5f, 3.9f, 0, 1, 1, 1), false);
	c[n++] = tri_cmd(0, vertex(50.3f, 40.1f, 0, 0, 0, 1), vertex(90.7f, 44.2f, 0, 0, 1, 0),
			 vertex(70.5f, 80.9f, 0, 1, 0, 0), false);
	both(g, s, c, n);
	if (getenv("BLUE_GPU_DEBUG"))
		printf("gpu: antialiased triangles: %u pixels off by more than 1, %u by more than 3\n", differing(1),
		       differing(3));
	if (getenv("BLUE_GPU_DUMP"))
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++)
				if (channel_diff(cpu_color[y * W + x], gpu_color[y * W + x]) > 3)
					printf("%d,%d: cpu %08x gpu %08x\n", x, y, cpu_color[y * W + x],
					       gpu_color[y * W + x]);
	CHECK_EQ(differing(3), 0);
	CHECK(differing(1) <= 8);
	unsigned partial = 0;
	for (unsigned k = 0; k < W * H; k++)
		partial += cpu_color[k] != 0xFF203040u;
	CHECK(partial > 1000);
	/* in perspective z (the 1/w tested, and past the triangle's edges its plane carried on: below 0 as 1/w goes) */
	c[0] = clear_cmd(0xFF203040u, raster_far(&s[4]));
	c[0].state = 4;
	n = 1;
	struct raster_vertex p[3] = { vertex(14.2f, 14.1f, 0, 0.8f, 0.8f, 0.2f), vertex(25.2f, 15.1f, 0, 0.8f, 0.8f, 0.2f),
				      vertex(19.9f, 26.6f, 0, 0.8f, 0.8f, 0.2f) };
	for (int k = 0; k < 3; k++)
		p[k].invw = 1 + 0.25f * (float)k;
	c[n++] = tri_cmd(4, p[0], p[1], p[2], false);
	for (int k = 0; k < 3; k++) {
		p[k].x += 4.5f;
		p[k].y += 3.5f;
		p[k].invw = 3 - 0.5f * (float)k;
		p[k].color[0][1] = 0.1f;
	}
	c[n++] = tri_cmd(4, p[0], p[1], p[2], false);
	both(g, s, c, n);
	CHECK_EQ(differing(3), 0);
	gpu_texture_free(g, &tx);
}

/*
 * Auxiliary color buffers: what raster.c draws in them (clears, triangles,
 * a smooth line, pixels, the depth shared with the color's), read back from
 * the GPU's
 */
static void test_aux(struct gpu *g)
{
	static uint32_t aux_color[2][W * H], aux_gpu[2][W * H], texels[4 * 4];
	for (unsigned k = 0; k < 16; k++)
		texels[k] = 0xFF000000u | (k % 4 * 64) << 16 | (k / 4 * 64) << 8 | 0x40;
	struct raster_texture image = { .levels = 1, .width = { 4 }, .height = { 4 }, .texels = { texels } };
	struct raster_state s[3] = { plain(), plain(), plain() };
	for (unsigned k = 0; k < 3; k++) {
		s[k].buffer = (uint8_t)k;
		s[k].z_func = RASTER_Z_LT;
		s[k].z_write = true;
		s[k].blend = RASTER_BLEND_NONE;
		s[k].all_fragments = true;
	}
	s[2].gl_points = true;
	s[2].smooth = true;
	s[2].width = 3;
	s[2].blend = RASTER_BLEND_FACTORS;
	s[2].blend_src = RASTER_F_SRC_ALPHA;
	s[2].blend_dst = RASTER_F_ONE_MINUS_SRC_ALPHA;
	struct raster_cmd c[10];
	memset(c, 0, sizeof c);
	unsigned n = 0;
	for (unsigned k = 0; k < 3; k++) {
		c[n] = clear_cmd(0xFF000000u | 0x102030u * (k + 1), 1);
		c[n++].state = k;
	}
	c[n++] = tri_cmd(1, vertex(3.3f, 4.6f, 0.5f, 1, 0.5f, 0.25f), vertex(40.2f, 9.9f, 0.5f, 0.2f, 1, 0.6f),
			 vertex(17.7f, 38.1f, 0.5f, 0.3f, 0.2f, 1), false);
	c[n++] = tri_cmd(2, vertex(3.3f, 4.6f, 0.5f, 1, 1, 0), vertex(40.2f, 9.9f, 0.5f, 1, 1, 0),
			 vertex(17.7f, 38.1f, 0.5f, 1, 1, 0), false);     /* (fails the depth the first wrote) */
	c[n++] = tri_cmd(2, vertex(40.3f, 20.6f, 0.25f, 0, 1, 1), vertex(60.2f, 24.9f, 0.25f, 0, 1, 1),
			 vertex(45.7f, 44.3f, 0.25f, 0, 1, 1), false);
	c[n++] = tri_cmd(0, vertex(41.3f, 21.6f, 0.75f, 1, 0, 1), vertex(61.2f, 25.9f, 0.75f, 1, 0, 1),
			 vertex(46.7f, 45.3f, 0.75f, 1, 0, 1), false);    /* (and the color buffer's: nearer already) */
	c[n].kind = RASTER_CMD_LINE;
	c[n].state = 2;
	c[n].v[0] = vertex(2.5f, 44.5f, 0.1f, 1, 1, 1);
	c[n].v[1] = vertex(36.5f, 30.5f, 0.1f, 1, 1, 1);
	n++;
	c[n].kind = RASTER_CMD_PIXELS;
	c[n].state = 1;
	c[n].pixels = RASTER_PIXELS_COLOR;
	c[n].image = &image;
	c[n].v[0] = vertex(20, 40, 0.2f, 1, 1, 1);
	c[n].v[1].x = 3;
	c[n].v[1].y = -3;
	n++;
	/* raster.c's */
	static uint32_t main_cpu[W * H];
	struct raster_target t = { W, H, main_cpu, cpu_depth, NULL, { aux_color[0], aux_color[1] } };
	raster_run(&t, s, c, n);
	/* the GPU's */
	struct gpu_target *gt = gpu_target_new_aux(g, W, H, 2);
	CHECK(gt != NULL);
	if (!gt)
		return;
	gpu_start(g, gt, s, c, n);
	CHECK(gpu_read(g, gt, gpu_color));
	CHECK(gpu_read_aux(g, gt, 0, aux_gpu[0]));
	CHECK(gpu_read_aux(g, gt, 1, aux_gpu[1]));
	CHECK(!gpu_read_aux(g, gt, 2, aux_gpu[1]));
	unsigned off[3] = { 0, 0, 0 }, drawn = 0;
	for (unsigned k = 0; k < W * H; k++) {
		off[0] += channel_diff(main_cpu[k], gpu_color[k]) > 3;
		off[1] += channel_diff(aux_color[0][k], aux_gpu[0][k]) > 3;
		off[2] += channel_diff(aux_color[1][k], aux_gpu[1][k]) > 3;
		drawn += aux_color[0][k] != 0xFF204060u || aux_color[1][k] != 0xFF306090u;
	}
	CHECK(off[0] == 0 && off[1] == 0 && off[2] == 0);
	CHECK(drawn > 400);
	CHECK_EQ(main_cpu[10 * W + 10], 0xFF102030u);
	gpu_target_free(g, gt);
	gpu_texture_free(g, &image);
}

/*
 * A state that leaves some of a color's bits (an index's mask) is more than
 * the GPU's color mask can do: a surface drawing on the GPU is read back
 * and drawn in software from the command on, and comes out as a software
 * surface's does
 */
static void test_partial_mask(struct gpu *g)
{
	struct surface gpu_surface, soft;
	CHECK(surface_init_aux(&gpu_surface, W, H, g, 1));
	CHECK(surface_init_aux(&soft, W, H, NULL, 1));
	CHECK(gpu_surface.gpu != NULL && soft.gpu == NULL);
	struct raster_state s[4] = { plain(), plain(), plain(), plain() };
	for (unsigned k = 0; k < 4; k++) {
		s[k].z_func = RASTER_Z_LT;
		s[k].z_write = true;
		s[k].blend = RASTER_BLEND_NONE;
	}
	s[1].color_keep = 0xFFF0FFFFu;                          /* (the red byte's high nibble kept) */
	s[2].color_keep = 0xFF0FFFFFu;
	s[2].buffer = 1;
	s[3].color_keep = 0xFFFFFFFFu;
	for (int pass = 0; pass < 2; pass++) {
		struct surface *sf = pass ? &soft : &gpu_surface;
		for (unsigned k = 0; k < 6; k++) {
			unsigned state = k < 2 ? 0 : k < 3 ? 1 : k < 4 ? 0 : k < 5 ? 2 : 3;
			struct raster_cmd *c = surface_cmd(sf, &s[state], k == 0 ? RASTER_CMD_CLEAR : RASTER_CMD_TRIANGLE);
			CHECK(c != NULL);
			if (!c)
				continue;
			if (k == 0) {
				c->rect[2] = W;
				c->rect[3] = H;
				c->clear_color = c->clear_depth = true;
				c->argb = 0xFF8090A0u;
				c->z = 1;
				continue;
			}
			float x = 4.5f + 7 * (float)k;
			c->v[0] = vertex(x, 3.3f, 0.5f - 0.05f * (float)k, 0.9f, 0.3f, 0.1f);
			c->v[1] = vertex(x + 22.5f, 9.1f, 0.5f - 0.05f * (float)k, 0.9f, 0.3f, 0.1f);
			c->v[2] = vertex(x + 3.1f, 40.6f, 0.5f - 0.05f * (float)k, 0.9f, 0.3f, 0.1f);
			if (pass == 0 && k == 1)
				CHECK(sf->gpu != NULL);                 /* (still on the GPU until the partial mask) */
		}
		CHECK(surface_finish(sf));
		CHECK(surface_read_depth(sf));
		CHECK(surface_read_aux(sf, 0));
	}
	CHECK(gpu_surface.gpu == NULL && soft.gpu == NULL);
	unsigned off = 0, drawn = 0, aux = 0;
	for (unsigned k = 0; k < W * H; k++) {
		off += channel_diff(gpu_surface.target.color[k], soft.target.color[k]) > 3 ||
		       gpu_surface.target.depth[k] != soft.target.depth[k] ||
		       channel_diff(gpu_surface.target.aux[0][k], soft.target.aux[0][k]) > 0;
		drawn += (soft.target.color[k] & 0x00F00000u) != (0xFF8090A0u & 0x00F00000u);
		aux += soft.target.aux[0][k] != 0;
	}
	CHECK_EQ(off, 0);
	CHECK(drawn > 300 && aux > 100);
	surface_free(&gpu_surface);
	surface_free(&soft);
}

/*
 * GL_EXT_texture_lod_bias: squares whose level of detail is the same at
 * every pixel (32 texels over 12, 6 and 20 pixels), on either unit or both,
 * and a line, biased up and down: the same levels as raster.c's, exactly
 */
static void test_lod_bias(struct gpu *g)
{
	static const uint32_t colors[6] = { 0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0xFFFFFF00u, 0xFF00FFFFu,
					    0xFFFF00FFu };
	static uint32_t texels[32 * 32 + 16 * 16 + 8 * 8 + 4 * 4 + 2 * 2 + 1];
	struct raster_texture tx = { .levels = 6 };
	uint32_t *t = texels;
	for (unsigned k = 0; k < 6; k++) {
		tx.width[k] = tx.height[k] = 32u >> k;
		tx.texels[k] = t;
		for (unsigned i = 0; i < tx.width[k] * tx.height[k]; i++)
			*t++ = colors[k];
	}
	enum { N = 6 };
	static const float bias[N][2] = { { 0, 0 }, { 1, 0 }, { -1.2f, 0 }, { 0, 2.3f }, { 0.6f, -0.7f }, { 9, 0 } };
	struct raster_state s[N];
	for (unsigned k = 0; k < N; k++) {
		s[k] = plain();
		s[k].blend = RASTER_BLEND_NONE;
		s[k].all_fragments = true;
		s[k].gl_points = true;
		for (unsigned u = 0; u < 2; u++) {
			s[k].unit[u].texture = &tx;
			s[k].unit[u].min_filter = RASTER_NEAREST_MIPMAP_NEAREST;
			s[k].unit[u].mag_filter = RASTER_NEAREST;
			s[k].lod[u].bias = bias[k][u];
		}
		s[k].stages = 1;                /* (unit 0's texture, unit 1's, or both added) */
		s[k].stage[0].op[0] = s[k].stage[0].op[1] = k == 4 ? RASTER_OP_ADD : RASTER_OP_REPLACE;
		s[k].stage[0].arg[0][0] = s[k].stage[0].arg[1][0] = k == 3 ? RASTER_TEXTURE0 + 1 : RASTER_TEXTURE0;
		s[k].stage[0].arg[0][1] = s[k].stage[0].arg[1][1] = RASTER_TEXTURE0 + 1;
	}
	struct raster_cmd c[1 + 2 * 3 * N + N];
	memset(c, 0, sizeof c);
	c[0] = clear_cmd(0xFF203040u, 1);
	unsigned n = 1;
	static const float size[3] = { 12, 6, 20 };
	for (unsigned k = 0; k < N; k++)
		for (unsigned j = 0; j < 3; j++) {
			float x = 1 + 21 * (float)j, y = 1 + 7.5f * (float)k, d = size[j] < 7 ? size[j] : 7;
			struct raster_vertex v[4] = { vertex(x, y, 0, 1, 1, 1), vertex(x + size[j], y, 0, 1, 1, 1),
						      vertex(x + size[j], y + d, 0, 1, 1, 1), vertex(x, y + d, 0, 1, 1, 1) };
			for (int q = 0; q < 4; q++)
				for (unsigned u = 0; u < 2; u++) {
					v[q].tex[u][0] = q == 1 || q == 2 ? 1.0f : 0.0f;
					v[q].tex[u][1] = (q >= 2 ? d : 0) / size[j];
					v[q].tex[u][2] = 1;
				}
			c[n++] = tri_cmd(k, v[0], v[1], v[2], true);
			c[n++] = tri_cmd(k, v[0], v[2], v[3], true);
		}
	for (unsigned k = 0; k < N; k++) {             /* (lines: 32 texels along 24 pixels) */
		c[n].kind = RASTER_CMD_LINE;
		c[n].state = k;
		c[n].textured = true;
		c[n].v[0] = vertex(1, 46.5f - (float)k, 0, 1, 1, 1);
		c[n].v[1] = vertex(25, 46.5f - (float)k, 0, 1, 1, 1);
		for (unsigned u = 0; u < 2; u++) {
			c[n].v[0].tex[u][1] = c[n].v[1].tex[u][1] = 0.5f;
			c[n].v[1].tex[u][0] = 1;
			c[n].v[0].tex[u][2] = c[n].v[1].tex[u][2] = 1;
		}
		n++;
	}
	both(g, s, c, n);
	if (getenv("BLUE_GPU_DEBUG"))
		printf("gpu: LOD bias: %u pixels differ\n", differing(0));
	CHECK_EQ(differing(0), 0);
	unsigned seen = 0;                      /* (the levels drawn) */
	for (unsigned k = 0; k < W * H; k++)
		for (unsigned l = 0; l < 6; l++)
			seen |= cpu_color[k] == colors[l] ? 1u << l : 0;
	CHECK(seen == 0x3F);
}

/*
 * GL_TEXTURE_MIN_LOD and _MAX_LOD (the GPU's sampler's): squares whose
 * coordinates change (32 texels over 12 pixels) and don't, and points, with
 * levels of detail clamped from above and below, biased too, on either
 * unit: raster.c's levels, exactly
 */
static void test_lod_range(struct gpu *g)
{
	static const uint32_t colors[6] = { 0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0xFFFFFF00u, 0xFF00FFFFu,
					    0xFFFF00FFu };
	static uint32_t texels[32 * 32 + 16 * 16 + 8 * 8 + 4 * 4 + 2 * 2 + 1];
	struct raster_texture tx = { .levels = 6 };
	uint32_t *t = texels;
	for (unsigned k = 0; k < 6; k++) {
		tx.width[k] = tx.height[k] = 32u >> k;
		tx.texels[k] = t;
		for (unsigned i = 0; i < tx.width[k] * tx.height[k]; i++)
			*t++ = colors[k];
	}
	enum { N = 5 };
	static const struct {
		unsigned unit;
		float bias, min, max;
	} clamp[N] = { { 0, 0, 2.7f, 1000 }, { 0, 2, -1000, 1.3f }, { 1, 0, 1.2f, 1.2f }, { 0, -3, 0.8f, 2 },
		       { 1, 0, 4.6f, 1000 } };
	struct raster_state s[N];
	for (unsigned k = 0; k < N; k++) {
		s[k] = plain();
		s[k].blend = RASTER_BLEND_NONE;
		s[k].all_fragments = true;
		s[k].gl_points = true;
		struct raster_unit *u = &s[k].unit[clamp[k].unit];
		u->texture = &tx;
		u->min_filter = RASTER_NEAREST_MIPMAP_NEAREST;
		u->mag_filter = RASTER_NEAREST;
		struct raster_lod *l = &s[k].lod[clamp[k].unit];
		l->bias = clamp[k].bias;
		l->clamped = true;
		l->min = clamp[k].min;
		l->max = clamp[k].max;
		s[k].stages = 1;
		s[k].stage[0].arg[0][0] = s[k].stage[0].arg[1][0] = (uint8_t)(RASTER_TEXTURE0 + clamp[k].unit);
	}
	struct raster_cmd c[1 + 5 * N];
	memset(c, 0, sizeof c);
	c[0] = clear_cmd(0xFF203040u, 1);
	unsigned n = 1;
	for (unsigned k = 0; k < N; k++)
		for (int constant = 0; constant < 2; constant++) {
			float x = 2 + 16 * (float)constant, y = 2 + 9 * (float)k;
			struct raster_vertex v[4] = { vertex(x, y, 0, 1, 1, 1), vertex(x + 12, y, 0, 1, 1, 1),
						      vertex(x + 12, y + 7, 0, 1, 1, 1), vertex(x, y + 7, 0, 1, 1, 1) };
			for (int q = 0; q < 4; q++)
				for (unsigned u = 0; u < 2; u++) {
					v[q].tex[u][0] = constant ? 0.3f : q == 1 || q == 2 ? 1.0f : 0.0f;
					v[q].tex[u][1] = constant ? 0.6f : q >= 2 ? 7.0f / 12 : 0.0f;
					v[q].tex[u][2] = 1;
				}
			c[n++] = tri_cmd(k, v[0], v[1], v[2], true);
			c[n++] = tri_cmd(k, v[0], v[2], v[3], true);
			if (constant) {
				c[n].kind = RASTER_CMD_POINT;
				c[n].state = k;
				c[n].textured = true;
				c[n].v[0] = vertex(40.5f, y + 3.5f, 0, 1, 1, 1);
				c[n].v[0].tex[0][2] = c[n].v[0].tex[1][2] = 1;
				n++;
			}
		}
	for (unsigned k = 0; k < N; k++)
		s[k].width = 3;
	both(g, s, c, n);
	if (getenv("BLUE_GPU_DEBUG"))
		printf("gpu: LOD ranges: %u pixels differ\n", differing(0));
	CHECK_EQ(differing(0), 0);
	unsigned seen = 0;
	for (unsigned k = 0; k < W * H; k++)
		for (unsigned l = 0; l < 6; l++)
			seen |= cpu_color[k] == colors[l] ? 1u << l : 0;
	CHECK(seen == 0x2B);                    /* (levels 0, 1, 3 and 5) */
}

/*
 * Frames drawn and read back in the background (surface_finish_start() and _end()): the same pixels as
 * surface_finish()'s, which software surfaces' two parts give too; frames in a row with the target's color
 * buffer kept apart; and a failed job found at the end, the frame lost and the surface drawn in software
 */
static void record_scene(struct surface *s, unsigned frame)
{
	struct raster_state st = plain();
	st.z_func = RASTER_Z_LT;
	st.z_write = true;
	st.blend = RASTER_BLEND_NONE;
	struct raster_cmd *c = surface_cmd(s, &st, RASTER_CMD_CLEAR);
	CHECK(c != NULL);
	c->rect[2] = W;
	c->rect[3] = H;
	c->clear_color = c->clear_depth = true;
	c->argb = 0xFF102030u;
	c->z = 1;
	for (unsigned k = 0; k < 40; k++) {
		float x = (float)((k * 11 + frame * 5) % 50), y = (float)((k * 7 + frame * 3) % 36), z = 0.9f - 0.02f * (float)k;
		c = surface_cmd(s, &st, RASTER_CMD_TRIANGLE);
		CHECK(c != NULL);
		float r = (float)(k % 3) / 2, gr = (float)(k % 5) / 4, b = (float)(k % 7) / 6;
		c->v[0] = vertex(x, y, z, r, gr, b);
		c->v[1] = vertex(x + 14, y + 2, z, gr, b, r);
		c->v[2] = vertex(x + 3, y + 12, z, b, r, gr);
	}
}

static void test_background_read(struct gpu *g)
{
	struct surface sync, async, soft;
	CHECK(surface_init(&sync, W, H, g) && surface_init(&async, W, H, g) && surface_init(&soft, W, H, NULL));
	CHECK(sync.gpu && async.gpu);
	for (unsigned frame = 0; frame < 4; frame++) {
		record_scene(&sync, frame);
		record_scene(&async, frame);
		record_scene(&soft, frame);
		CHECK(surface_finish(&sync));
		surface_finish_start(&async);
		surface_finish_start(&soft);
		CHECK(surface_finish_end(&async) && surface_finish_end(&soft));
		CHECK(!surface_pending(&async) && !surface_busy(&async));
		CHECK(!memcmp(sync.target.color, async.target.color, sizeof cpu_color));
		unsigned off = 0;
		for (unsigned k = 0; k < W * H; k++)
			off += channel_diff(soft.target.color[k], async.target.color[k]) > 12;
		CHECK(off < W * H / 30);
	}
	/* a frame with nothing recorded after one that read back: the target as it was */
	surface_finish_start(&async);
	CHECK(surface_finish_end(&async));
	CHECK(!memcmp(sync.target.color, async.target.color, sizeof cpu_color));
	/* another surface's frame meanwhile waits for the background one */
	record_scene(&sync, 9);
	record_scene(&async, 9);
	surface_finish_start(&async);
	CHECK(surface_finish(&sync));
	CHECK(surface_finish_end(&async));
	CHECK(!memcmp(sync.target.color, async.target.color, sizeof cpu_color));
	surface_free(&sync);
	surface_free(&async);
	surface_free(&soft);
}

static void test_background_failure(void)
{
	setenv("BLUE_GPU_FAIL", "3", 1);
	struct gpu *g = gpu_open(true);
	unsetenv("BLUE_GPU_FAIL");
	if (!g || !gpu_ready(g, NULL)) {
		gpu_close(g);
		return;
	}
	struct surface s;
	CHECK(surface_init(&s, W, H, g));                       /* job 1 */
	record_scene(&s, 0);
	CHECK(surface_finish(&s));                              /* 2 */
	record_scene(&s, 1);
	surface_finish_start(&s);                               /* 3: fails */
	CHECK(!surface_finish_end(&s));
	CHECK(s.gpu == NULL && gpu_failed(g));
	record_scene(&s, 2);                                    /* (drawn in software from here) */
	CHECK(surface_finish(&s));
	surface_free(&s);
	gpu_close(g);
}

/*
 * BLUE_GL_BENCH=1: what the swap costs the emulation thread, speed rather than a test. A 640 x 480 frame of
 * depth-tested shaded triangles (3 times over) drawn on the GPU and read back, then the guest naps for
 * the rest of the frame's 16.7 ms (paced), or goes straight on to the next frame (unpaced); the
 * time the thread is held up by drawing and reading back, in ms (mean, median, 90th percentile): all in
 * surface_finish(), or from surface_finish_start() until the guest has napped
 * and surface_finish_end().
 */
enum { BENCH_W = 640, BENCH_H = 480, BENCH_FRAMES = 240 };

static uint64_t bench_now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

static void bench_sleep_until(uint64_t t)
{
	uint64_t now = bench_now();
	if (t > now) {
		struct timespec ts = { (time_t)((t - now) / 1000000000u), (long)((t - now) % 1000000000u) };
		nanosleep(&ts, NULL);
	}
}

static int bench_cmp(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}

static void bench_record(struct surface *s, unsigned frame, bool textured, const struct raster_texture *tx)
{
	struct raster_state st;
	memset(&st, 0, sizeof st);
	st.z_func = RASTER_Z_LT;
	st.z_write = true;
	st.blend = RASTER_BLEND_NONE;
	st.width = 1;
	st.clip_right = BENCH_W;
	st.clip_bottom = BENCH_H;
	if (textured) {
		st.unit[0].texture = tx;
		st.unit[0].min_filter = RASTER_LINEAR_MIPMAP_NEAREST;
		st.unit[0].mag_filter = RASTER_LINEAR;
		raster_rave_stages(&st, 0);
	}
	struct raster_cmd *c = surface_cmd(s, &st, RASTER_CMD_CLEAR);
	c->rect[2] = BENCH_W;
	c->rect[3] = BENCH_H;
	c->clear_color = c->clear_depth = true;
	c->argb = 0xFF102030u;
	c->z = 1;
	for (unsigned k = 0; k < 1600; k++) {
		float x = (float)((k * 37 + frame * 3) % 580), y = (float)((k * 53 + frame) % 420), z = 0.9f - 0.0005f * (float)k;
		c = surface_cmd(s, &st, RASTER_CMD_TRIANGLE);
		c->textured = textured;
		float r = (float)(k % 3) / 2, gr = (float)(k % 5) / 4, b = (float)(k % 7) / 6;
		c->v[0] = vertex(x, y, z, r, gr, b);
		c->v[1] = vertex(x + 110, y + 10, z, gr, b, r);
		c->v[2] = vertex(x + 30, y + 90, z, b, r, gr);
		for (int j = 0; j < 3; j++) {
			c->v[j].tex[0][0] = j == 1;
			c->v[j].tex[0][1] = j == 2;
			c->v[j].tex[0][2] = 1;
		}
	}
}

static void bench_frames(struct gpu *g, const char *name, bool background, bool paced)
{
	static uint32_t texels[64 * 64];
	for (unsigned k = 0; k < 64 * 64; k++)
		texels[k] = (k / 64 + k % 64) % 2 ? 0xFFE0E0E0u : 0xFF204080u;
	struct raster_texture tx = { .levels = 1, .width = { 64 }, .height = { 64 }, .texels = { texels } };
	struct surface s;
	CHECK(surface_init(&s, BENCH_W, BENCH_H, g));
	static double held[BENCH_FRAMES];
	uint64_t period = 16667000u, next = bench_now() + period, draw0, read0, u0, u1;
	double sum = 0;
	for (unsigned frame = 0; frame < BENCH_FRAMES + 30; frame++) {
		bench_record(&s, frame, true, &tx);
		uint64_t t0 = bench_now();
		if (background) {
			surface_finish_start(&s);
			uint64_t t1 = bench_now();
			bench_sleep_until(t1 + 8000000u);       /* (the guest naps: a frame's pacing) */
			uint64_t t2 = bench_now();
			CHECK(surface_finish_end(&s));
			uint64_t t3 = bench_now();
			if (frame >= 30)
				held[frame - 30] = 1e-6 * (double)(t1 - t0 + t3 - t2);
		} else {
			CHECK(surface_finish(&s));
			if (frame >= 30)
				held[frame - 30] = 1e-6 * (double)(bench_now() - t0);
		}
		if (frame == 29)
			gpu_times(g, &draw0, &read0, &u0, &u1);
		if (paced) {
			bench_sleep_until(next);
			next += period;
		}
	}
	uint64_t draw1, read1;
	gpu_times(g, &draw1, &read1, &u0, &u1);
	for (unsigned k = 0; k < BENCH_FRAMES; k++)
		sum += held[k];
	qsort(held, BENCH_FRAMES, sizeof held[0], bench_cmp);
	printf("gpu bench: %-34s held up %.2f / %.2f / %.2f ms (GPU thread: drawing %.2f, reading back %.2f ms a frame)\n", name,
	       sum / BENCH_FRAMES, held[BENCH_FRAMES / 2], held[BENCH_FRAMES * 9 / 10],
	       1e-6 * (double)(draw1 - draw0) / BENCH_FRAMES, 1e-6 * (double)(read1 - read0) / BENCH_FRAMES);
	surface_free(&s);
}

static void bench(struct gpu *g)
{
	bench_frames(g, "all at the swap, paced", false, true);
	bench_frames(g, "in the background, paced", true, true);
	bench_frames(g, "all at the swap, unpaced", false, false);
}

/* A failed job: everything after it is refused, and freeing still works */
static void test_failure(void)
{
	setenv("BLUE_GPU_FAIL", "3", 1);
	struct gpu *g = gpu_open(true);
	unsetenv("BLUE_GPU_FAIL");
	if (!g || !gpu_ready(g, NULL)) {
		gpu_close(g);
		return;
	}
	struct raster_state s[1] = { plain() };
	struct raster_cmd cmds[1] = { clear_cmd(0xFF00FF00u, 1) };
	struct gpu_target *t = gpu_target_new(g, W, H);         /* job 1 */
	CHECK(t != NULL);
	gpu_start(g, t, s, cmds, 1);                            /* 2 */
	CHECK(gpu_read(g, t, gpu_color));                       /* 3: fails */
	CHECK(gpu_failed(g));
	CHECK(gpu_target_new(g, W, H) == NULL);
	gpu_target_free(g, t);
	gpu_close(g);
}

void test_gpu(void)
{
	struct gpu *g = gpu_open(true);
	const char *why = NULL;
	if (!g || !gpu_ready(g, &why)) {
		const char *need = getenv("BLUE_TEST_GPU");
		printf("gpu    skipped (%s)\n", why ? why : "no thread");
		CHECK(!(need && strcmp(need, "1") == 0));
		gpu_close(g);
		return;
	}
	test_coverage(g);
	test_past_edges(g);
	test_depth(g);
	test_texture(g);
	test_exact(g);
	test_copy(g);
	test_random(g);
	test_multitexture(g);
	test_blend_factors(g);
	test_pipeline(g);
	test_gl(g);
	test_aa(g);
	test_aux(g);
	test_partial_mask(g);
	test_lod_bias(g);
	test_lod_range(g);
	test_background_read(g);
	if (getenv("BLUE_GL_BENCH"))
		bench(g);
	CHECK(!gpu_failed(g));
	gpu_close(g);
	test_failure();
	test_background_failure();
}
