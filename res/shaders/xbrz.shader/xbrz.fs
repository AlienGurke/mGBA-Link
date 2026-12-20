/*
   xBRZ pixel-art scaler for mGBA-Link, at the size of the window ("freescale")
   xBRZ: Copyright (C) Zenju (zenju AT gmx DOT de), GPL-3.0 (with the HqMAME exception)
   The freescale idea (blending by the distance to each edge line at any output size)
   after the libretro xbrz-freescale shader. This file: GPL-3.0-or-later.

   This program is free software: you can redistribute it and/or modify it under the terms
   of the GNU General Public License as published by the Free Software Foundation, either
   version 3 of the License, or (at your option) any later version.
   This program is distributed in the hope that it will be useful, but WITHOUT ANY
   WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
   PARTICULAR PURPOSE. See the GNU General Public License for more details.
*/
varying vec2 texCoord;
uniform sampler2D tex;
uniform vec2 texSize;

// With the OpenGL renderer at a higher resolution (2x-10x) the picture comes in already made
// bigger: plain pixels as blocks of n x n, rotated/zoomed parts (Mode 7) in fine detail. The
// filter works on the game's own pixels (the blocks) and keeps the fine detail where there is
// some. native: the game's size, n: the factor.
vec2 native;
float n;

const float BLEND_NONE = 0.0;
const float BLEND_NORMAL = 1.0;
const float BLEND_DOMINANT = 2.0;
const float LUMINANCE_WEIGHT = 1.0;
const float EQUAL_COLOR_TOLERANCE = 30.0 / 255.0;
const float STEEP_DIRECTION_THRESHOLD = 2.2;
const float DOMINANT_DIRECTION_THRESHOLD = 3.6;

vec2 cell;

float dist(vec3 a, vec3 b) {
	const vec3 w = vec3(0.2627, 0.6780, 0.0593);
	const float scaleB = 0.5 / (1.0 - 0.0593);
	const float scaleR = 0.5 / (1.0 - 0.2627);
	vec3 d = a - b;
	float y = dot(d, w);
	float cb = scaleB * (d.b - y);
	float cr = scaleR * (d.r - y);
	return sqrt((LUMINANCE_WEIGHT * y) * (LUMINANCE_WEIGHT * y) + cb * cb + cr * cr);
}

bool same(vec3 a, vec3 b) { return dist(a, b) < EQUAL_COLOR_TOLERANCE; }

// a corner of the pixel turned to the bottom right: offset there -> the real offset
vec2 turn(vec2 v, int r) {
	if (r == 1) return vec2(-v.y, v.x);
	if (r == 2) return vec2(-v.x, -v.y);
	if (r == 3) return vec2(v.y, -v.x);
	return v;
}

// the other way: the real position -> turned
vec2 turnBack(vec2 v, int r) {
	if (r == 1) return vec2(v.y, -v.x);
	if (r == 2) return vec2(-v.x, -v.y);
	if (r == 3) return vec2(-v.y, v.x);
	return v;
}

// a pixel around this one (x to the right, y down; the texture's y goes the other way)
vec3 S(float x, float y, int r) {
	vec2 o = turn(vec2(x, y), r);
	vec2 c = clamp(cell + vec2(o.x, -o.y), vec2(0.0), native - 1.0);
	return texture2D(tex, (c + 0.5) / native).rgb;
}

// how the bottom right corner (turned by r) of the pixel is blended
float cornerBlend(int r) {
	vec3 B = S(0.0, -1.0, r), C = S(1.0, -1.0, r), D = S(-1.0, 0.0, r), E = S(0.0, 0.0, r);
	vec3 F = S(1.0, 0.0, r), G = S(-1.0, 1.0, r), H = S(0.0, 1.0, r), I = S(1.0, 1.0, r);
	if ((E == F && H == I) || (E == H && F == I)) return BLEND_NONE;
	float hf = dist(G, E) + dist(E, C) + dist(S(0.0, 2.0, r), I) + dist(I, S(2.0, 0.0, r)) + 4.0 * dist(H, F);
	float ei = dist(D, H) + dist(H, S(1.0, 2.0, r)) + dist(B, F) + dist(F, S(2.0, 1.0, r)) + 4.0 * dist(E, I);
	if (hf < ei && E != F && E != H) {
		return DOMINANT_DIRECTION_THRESHOLD * hf < ei ? BLEND_DOMINANT : BLEND_NORMAL;
	}
	return BLEND_NONE;
}

float leftRatio(vec2 center, vec2 origin, vec2 direction, vec2 scale) {
	vec2 p0 = center - origin;
	vec2 proj = direction * (dot(p0, direction) / dot(direction, direction));
	vec2 distv = p0 - proj;
	vec2 orth = vec2(-direction.y, direction.x);
	float side = sign(dot(p0, orth));
	float v = side * length(distv * scale);
	return smoothstep(-0.7071068, 0.7071068, v);
}

// blend the corner turned by r into res; prev/next: the corners next to it (the one before
// pairs with G, the one after with C)
vec3 blendCorner(vec3 res, int r, float b, float prev, float next, vec2 pos, vec2 scale) {
	if (b == BLEND_NONE) return res;
	vec3 B = S(0.0, -1.0, r), C = S(1.0, -1.0, r), D = S(-1.0, 0.0, r), E = S(0.0, 0.0, r);
	vec3 F = S(1.0, 0.0, r), G = S(-1.0, 1.0, r), H = S(0.0, 1.0, r), I = S(1.0, 1.0, r);
	bool doLine = b == BLEND_DOMINANT ||
	              !((prev != BLEND_NONE && !same(E, G)) || (next != BLEND_NONE && !same(E, C)) ||
	                (same(G, H) && same(H, I) && same(I, F) && same(F, C) && !same(E, I)));
	vec2 origin = vec2(0.0, 0.7071068);
	vec2 direction = vec2(1.0, -1.0);
	if (doLine) {
		float fg = dist(F, G);
		float hc = dist(H, C);
		bool shallow = STEEP_DIRECTION_THRESHOLD * fg <= hc && E != G && D != G;
		bool steep = STEEP_DIRECTION_THRESHOLD * hc <= fg && E != C && B != C;
		origin = shallow ? vec2(0.0, 0.25) : vec2(0.0, 0.5);
		direction.x += shallow ? 1.0 : 0.0;
		direction.y -= steep ? 1.0 : 0.0;
	}
	vec3 px = dist(E, F) <= dist(E, H) ? F : H;
	vec2 tp = turnBack(pos, r);
	vec2 ts = (r == 1 || r == 3) ? scale.yx : scale;
	return mix(res, px, leftRatio(tp, origin, direction, ts));
}

#ifdef GL_ES
vec2 outScale(vec2 p) { return vec2(4.0); }
#else
// output pixels per game pixel (the pass is as big as the window)
vec2 outScale(vec2 p) { return 1.0 / max(abs(vec2(dFdx(p.x), dFdy(p.y))), vec2(0.0001)); }
#endif

// the hi-res picture at texel t (whole numbers)
vec3 hi(vec2 t) { return texture2D(tex, (t + 0.5) / texSize).rgb; }

void main() {
	// how much bigger the picture already is (GBA: 240 wide; anything else: as it is)
	n = 1.0;
	float k = floor(texSize.x / 240.0 + 0.5);
	if (k >= 2.0 && abs(texSize.x - 240.0 * k) < 0.5) n = k;
	native = texSize / n;
	vec2 p = texCoord * native;
	cell = floor(p);
	vec2 f = fract(p);
	vec2 pos = vec2(f.x - 0.5, 0.5 - f.y);   // in the pixel, y down
	vec2 scale = outScale(p);

	// the corners: 0 bottom right, 1 bottom left, 2 top left, 3 top right
	float b0 = cornerBlend(0);
	float b1 = cornerBlend(1);
	float b2 = cornerBlend(2);
	float b3 = cornerBlend(3);

	vec3 res = S(0.0, 0.0, 0);
	res = blendCorner(res, 0, b0, b3, b1, pos, scale);
	res = blendCorner(res, 1, b1, b0, b2, pos, scale);
	res = blendCorner(res, 2, b2, b1, b3, pos, scale);
	res = blendCorner(res, 3, b3, b2, b0, pos, scale);
	if (n > 1.0) {
		// a block that is not one colour: the renderer drew finer detail here (rotated or
		// zoomed) - that stays as it is
		vec2 b = cell * n;
		vec3 c0 = hi(b);
		if (hi(b + vec2(n - 1.0, 0.0)) != c0 || hi(b + vec2(0.0, n - 1.0)) != c0 ||
		    hi(b + vec2(n - 1.0)) != c0 || hi(b + vec2(floor(n * 0.5))) != c0) {
			res = texture2D(tex, texCoord).rgb;
		}
	}
	gl_FragColor = vec4(res, 1.0);
}
