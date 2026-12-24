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

// This pass is 512 x 224 (enough for the Super Game Boy's border): at its start the game's picture
// as it is (GBA 240 x 160, Game Boy 160 x 144), to the right of it per pixel the blend of its four
// corners (0 none, 1 normal, 2 dominant, 3 only rounded; as one number 0-255 in red). Green and blue there: the size.
// With the OpenGL renderer at a higher resolution the picture comes in as blocks of n x n:
// one pixel of each is read. native: the game's size, n: the factor.
vec2 native;
float n;
vec2 cell;
bool outlineEnd = false;   // this pixel is the end of an outline (see outline())
const float BLEND_NONE = 0.0;
const float BLEND_NORMAL = 1.0;
const float BLEND_DOMINANT = 2.0;
const float BLEND_ROUND = 3.0;   // the tip of the corner only, never a whole edge
const float LUMINANCE_WEIGHT = 1.0;
const float EQUAL_COLOR_TOLERANCE = 30.0 / 255.0;
const float STEEP_DIRECTION_THRESHOLD = 2.2;
const float DOMINANT_DIRECTION_THRESHOLD = 3.6;
const float TIE = 0.01;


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

float light(vec3 c) { return dot(c, vec3(0.2627, 0.6780, 0.0593)); }

bool skin(vec3 c, float dark) {
	return c.r - c.b > 0.12 && c.g < 0.9 * c.r && c.g > c.b && light(c) - dark > 0.25;
}

// 1 if the pixel p has the color c
float like(vec2 p, int r, vec3 c) { return same(S(p.x, p.y, r), c) ? 1.0 : 0.0; }

// is p a dot of its own: one pixel, or two on top of each other, that touches its color only
// across corners (one of them: q)? (v: up and down, h: left and right on the screen)
// Returns how many pixels it has (0: no dot).
int lonely(vec2 p, vec2 q, int r, vec2 v, vec2 h) {
	vec3 c = S(p.x, p.y, r);
	float up = like(p - v, r, c), down = like(p + v, r, c);
	if (up + down > 1.5 || like(p - h, r, c) + like(p + h, r, c) > 0.5) return 0;
	vec2 a = up > 0.5 ? p - v : p;      // the upper and
	vec2 b = down > 0.5 ? p + v : p;    // the lower end
	if (up + down > 0.5) {
		vec2 o = up > 0.5 ? a : b;
		if (like(o - h, r, c) + like(o + h, r, c) > 0.5) return 0;
	}
	float n = like(a - v - h, r, c) + like(a - v + h, r, c); // above and
	float m = like(b + v - h, r, c) + like(b + v + h, r, c); // below, across the corners
	if (like(q, r, c) < 0.5) return 0;
	// (two pixels: hair may touch them on both sides - but above and below at once is a line)
	if (up + down > 0.5) return min(n, m) < 0.5 ? 2 : 0;
	return n + m < 1.5 ? 1 : 0;
}

// The same on the Game Boy, which has no skin color: p, two pixels on top of each other, all
// around them one light color but for q - and q is hair (filled with a middle shade next to it, or
// more than a line thick), not the stroke of a letter
bool eyeGB(vec2 p, vec2 q, vec3 s, int r, vec2 v, vec2 h) {
	vec3 c = S(p.x, p.y, r);
	if (c != S(q.x, q.y, r)) return false;
	vec2 a = like(p - v, r, c) > 0.5 ? p - v : p;   // the upper one
	for (int y = -1; y <= 2; ++y) {
		for (int x = -1; x <= 1; ++x) {
			vec2 o = a + v * float(y) + h * float(x);
			if ((x == 0 && (y == 0 || y == 1)) || distance(o, q) < 0.5) continue;
			if (S(o.x, o.y, r) != s) return false;
		}
	}
	float lc = light(c), ls = light(s);
	for (int i = 0; i < 4; ++i) {
		vec2 d = i == 0 ? v : i == 1 ? -v : i == 2 ? h : -h;
		float l = light(S(q.x + d.x, q.y + d.y, r));
		if (l > lc + 0.1 && l < ls - 0.05) return true;
		vec2 e = i < 2 ? h : v;
		if (l < lc + 0.02 && ((like(q + e, r, c) > 0.5 && like(q + d + e, r, c) > 0.5) ||
		                      (like(q - e, r, c) > 0.5 && like(q + d - e, r, c) > 0.5))) return true;
	}
	return false;
}

// Eyes: p and q, two dark pixels of a face that touch only across a corner, one of them a dot,
// the other one part of something bigger (hair). xBRZ takes that for a line and draws one from
// the hair to the eye - they stay apart here. s and t: the two pixels between them (skin)
bool eye(vec2 p, vec2 q, vec3 s, vec3 t, int r) {
	vec3 cp = S(p.x, p.y, r), cq = S(q.x, q.y, r);
	float dark = max(light(cp), light(cq));
	if (dark > 0.25 || !same(cp, cq)) return false;
	bool gb = s == t && light(s) - dark > 0.25;
	if ((!skin(s, dark) || !skin(t, dark)) && !gb) return false;
	vec2 v = turnBack(vec2(0.0, 1.0), r), h = turnBack(vec2(1.0, 0.0), r);
	int lp = lonely(p, q, r, v, h), lq = lonely(q, p, r, v, h);
	if ((lp > 0) == (lq > 0)) return false;
	if (!skin(s, dark) || !skin(t, dark)) {
		return lp + lq > 1 && (lp > 0 ? eyeGB(p, q, s, r, v, h) : eyeGB(q, p, s, r, v, h));
	}
	// two pixels on top of each other are an eye, whatever they touch (a strand may hang on the
	// hair only across a corner itself); a single one may be the end of a slanted line
	if (lp + lq > 1) return true;
	vec2 o = lp > 0 ? q : p;
	return like(o - v, r, cp) + like(o + v, r, cp) + like(o - h, r, cp) + like(o + h, r, cp) > 0.5;
}

bool grey(vec3 c) { return max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b)) < 0.09; }

// Writing: p and q, two dark grey pixels that touch only across a corner, s and t (paper, shadow)
// between them. xBRZ may join the paper instead and cut the letter (the W of Pokemon's font) -
// the strokes of a letter always belong together
bool ink(vec3 p, vec3 q, vec3 s, vec3 t) {
	return grey(p) && grey(s) && grey(t) && p == q && s != p && t != p &&
	       min(light(s), light(t)) > 0.7 && light(p) < 0.5;
}

// An outline: p and q, two dark pixels of the same color that touch only across a corner, each
// going on on one side at least (no dither pattern), with one light color between them
// (the same one on both sides). When both ways weigh the same, xBRZ joins neither and leaves a
// hard edge - the outline goes on here, but only the tip of the
// corner is rounded: gaps stay as deep as they are
bool outline(vec2 p, vec2 q, vec3 s, vec3 t, int r) {
	vec3 c = S(p.x, p.y, r);
	if (c != S(q.x, q.y, r) || light(c) > 0.25 || min(light(s), light(t)) - light(c) < 0.25 || s != t) return false;
	float a = like(p + vec2(1.0, 0.0), r, c) + like(p - vec2(1.0, 0.0), r, c) +
	          like(p + vec2(0.0, 1.0), r, c) + like(p - vec2(0.0, 1.0), r, c);
	float b = like(q + vec2(1.0, 0.0), r, c) + like(q - vec2(1.0, 0.0), r, c) +
	          like(q + vec2(0.0, 1.0), r, c) + like(q - vec2(0.0, 1.0), r, c);
	return min(a, b) > 0.5;
}

// An ear or a hand: p and the pixel next to it, a bar that touches the head or the body (more than
// a line, so no round letter) with both ends across a corner, on the side where q is; s and t: the
// two light pixels between p and q. It stays a bump of its own, with the gaps next to it
bool is(vec2 p, int r, vec3 c) { return S(p.x, p.y, r) == c; }
bool ear(vec2 p, vec2 q, vec3 s, vec3 t, int r) {
	vec3 c = S(p.x, p.y, r);
	if (!is(q, r, c) || s != t || light(c) > 0.25 || light(s) - light(c) < 0.25) return false;
	vec2 along = vec2(0.0, q.y - p.y), side = vec2(q.x - p.x, 0.0);
	if (!is(p - along, r, c)) {   // the bar goes away from q
		along = vec2(q.x - p.x, 0.0);
		side = vec2(0.0, q.y - p.y);
		if (!is(p - along, r, c)) return false;
	}
	vec2 o = p - along;
	if (is(p + along, r, c) || is(p + side, r, c) || is(p - side, r, c) ||
	    is(o - along, r, c) || is(o + side, r, c) || is(o - side, r, c)) return false;
	vec2 q2 = o - along + side;
	vec2 b = q + side, b2 = q2 + side;
	return is(q2, r, c) && is(b, r, c) && is(b2, r, c) &&
	       (is(b + along, r, c) || is(b - along, r, c)) && (is(b2 + along, r, c) || is(b2 - along, r, c));
}

// how the bottom right corner (turned by r) of the pixel is blended
float cornerBlend(int r) {
	vec3 B = S(0.0, -1.0, r), C = S(1.0, -1.0, r), D = S(-1.0, 0.0, r), E = S(0.0, 0.0, r);
	vec3 F = S(1.0, 0.0, r), G = S(-1.0, 1.0, r), H = S(0.0, 1.0, r), I = S(1.0, 1.0, r);
	if ((E == F && H == I) || (E == H && F == I)) return BLEND_NONE;
	float hf = dist(G, E) + dist(E, C) + dist(S(0.0, 2.0, r), I) + dist(I, S(2.0, 0.0, r)) + 4.0 * dist(H, F);
	float ei = dist(D, H) + dist(H, S(1.0, 2.0, r)) + dist(B, F) + dist(F, S(2.0, 1.0, r)) + 4.0 * dist(E, I);
	if (ink(E, I, F, H)) return BLEND_NONE;
	if (ink(F, H, E, I)) {
		return hf < ei && DOMINANT_DIRECTION_THRESHOLD * hf < ei ? BLEND_DOMINANT : BLEND_NORMAL;
	}
	if (eye(vec2(0.0), vec2(1.0, 1.0), F, H, r)) return BLEND_NORMAL;   // (round towards each other)
	if (eye(vec2(1.0, 0.0), vec2(0.0, 1.0), E, I, r)) return BLEND_NONE;
	if (ear(vec2(0.0), vec2(1.0, 1.0), F, H, r)) {
		outlineEnd = true;
		return BLEND_NONE;
	}
	if (ear(vec2(1.0, 1.0), vec2(0.0), F, H, r)) return BLEND_NONE;
	if (ear(vec2(1.0, 0.0), vec2(0.0, 1.0), E, I, r) || ear(vec2(0.0, 1.0), vec2(1.0, 0.0), E, I, r)) return BLEND_ROUND;
	if (abs(hf - ei) < TIE && outline(vec2(0.0), vec2(1.0, 1.0), F, H, r)) {
		outlineEnd = true;
		return BLEND_NONE;
	}
	if (abs(hf - ei) < TIE && outline(vec2(1.0, 0.0), vec2(0.0, 1.0), E, I, r)) return BLEND_ROUND;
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
	// which half, which game pixel
	vec2 o2 = floor(texCoord * vec2(512.0, 224.0));
	if (o2.x >= native.x * 2.0 || o2.y >= native.y) {
		gl_FragColor = vec4(0.0, (native - 1.0) / 255.0, 1.0);
		return;
	}
	bool blends = o2.x >= native.x;
	cell = vec2(blends ? o2.x - native.x : o2.x, o2.y);
	if (!blends) {
		gl_FragColor = vec4(S(0.0, 0.0, 0), 1.0);
		return;
	}
	vec4 b = vec4(cornerBlend(0), cornerBlend(1), cornerBlend(2), cornerBlend(3));
	// an ear or a hand is a short bar at the head or the body: rounded, not cut to a point
	if (outlineEnd) b = min(b, vec4(1.0)) * BLEND_ROUND;
	float v = dot(b, vec4(1.0, 4.0, 16.0, 64.0));
	gl_FragColor = vec4(v / 255.0, (native - 1.0) / 255.0, 1.0);
}
