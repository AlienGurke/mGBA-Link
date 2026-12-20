/*
   xBRZ pixel-art scaler for mGBA-Link, pass 1 of 2: the game's pixels and, next to them,
   how each of their corners is blended (once per game pixel - the expensive part)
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

// This pass is 480 x 160: left the GBA picture as it is (240 x 160), right per pixel the blend
// of its four corners (0 none, 1 normal, 2 dominant; as one number 0-80 in red).
// With the OpenGL renderer at a higher resolution the picture comes in as blocks of n x n:
// one pixel of each is read. native: the game's size, n: the factor.
vec2 native;
float n;
vec2 cell;
const float BLEND_NONE = 0.0;
const float BLEND_NORMAL = 1.0;
const float BLEND_DOMINANT = 2.0;
const float LUMINANCE_WEIGHT = 1.0;
const float EQUAL_COLOR_TOLERANCE = 30.0 / 255.0;
const float STEEP_DIRECTION_THRESHOLD = 2.2;
const float DOMINANT_DIRECTION_THRESHOLD = 3.6;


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

void main() {
	n = 1.0;
	float k = floor(texSize.x / 240.0 + 0.5);
	if (k >= 2.0 && abs(texSize.x - 240.0 * k) < 0.5) n = k;
	native = texSize / n;
	// this pass: 480 wide - which half, which game pixel
	vec2 o2 = floor(texCoord * vec2(native.x * 2.0, native.y));
	bool blends = o2.x >= native.x;
	cell = vec2(blends ? o2.x - native.x : o2.x, o2.y);
	if (!blends) {
		gl_FragColor = vec4(S(0.0, 0.0, 0), 1.0);
		return;
	}
	float v = cornerBlend(0) + 3.0 * cornerBlend(1) + 9.0 * cornerBlend(2) + 27.0 * cornerBlend(3);
	gl_FragColor = vec4(v / 255.0, 0.0, 0.0, 1.0);
}
