/*
   MMPX pixel-art scaler (2x per pass) for mGBA-Link
   MMPX: Copyright 2020 Morgan McGuire & Mara Gagiu, MIT license
   https://casual-effects.com/research/McGuire2021PixelArt/
   GLSL port after the C version (https://github.com/ITotalJustice/mmpx)

   Permission is hereby granted, free of charge, to any person obtaining a copy of this
   software and associated documentation files (the "Software"), to deal in the Software
   without restriction, including without limitation the rights to use, copy, modify, merge,
   publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons
   to whom the Software is furnished to do so, subject to the following conditions:
   The above copyright notice and this permission notice shall be included in all copies or
   substantial portions of the Software.
   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
*/
varying vec2 texCoord;
uniform sampler2D tex;
uniform vec2 texSize;

// The first pass works on the game's own pixels: with the OpenGL renderer at a higher
// resolution (2x-10x) the picture comes in as blocks of n x n - one pixel of each is read.
vec2 size;
float n;
vec2 cell;

// x to the right, y down
vec3 src(float x, float y) {
	vec2 c = clamp(cell + vec2(x, -y), vec2(0.0), size - 1.0);
	return texture2D(tex, (c + 0.5) / size).rgb;
}

// (in whole 0-255 steps: equal sums must compare equal - in fractions of 255 they could differ
// by a rounding step and flip a rule)
float luma(vec3 c) { return dot(floor(c * 255.0 + 0.5), vec3(1.0)); }
bool any3(vec3 b, vec3 a0, vec3 a1, vec3 a2) { return b == a0 || b == a1 || b == a2; }
bool all2(vec3 b, vec3 a0, vec3 a1) { return b == a0 && b == a1; }
bool all3(vec3 b, vec3 a0, vec3 a1, vec3 a2) { return b == a0 && b == a1 && b == a2; }
bool all4(vec3 b, vec3 a0, vec3 a1, vec3 a2, vec3 a3) { return b == a0 && b == a1 && b == a2 && b == a3; }
bool none2(vec3 b, vec3 a0, vec3 a1) { return b != a0 && b != a1; }
bool none4(vec3 b, vec3 a0, vec3 a1, vec3 a2, vec3 a3) { return b != a0 && b != a1 && b != a2 && b != a3; }

void main() {
	n = 1.0;
	float k = floor(texSize.x / 240.0 + 0.5);
	if (k >= 2.0 && abs(texSize.x - 240.0 * k) < 0.5) n = k;
	size = texSize / n;
	vec2 p = texCoord * size;
	cell = floor(p);

	vec3 A = src(-1.0, -1.0), B = src(0.0, -1.0), C = src(1.0, -1.0);
	vec3 D = src(-1.0, 0.0), E = src(0.0, 0.0), F = src(1.0, 0.0);
	vec3 G = src(-1.0, 1.0), H = src(0.0, 1.0), I = src(1.0, 1.0);

	// J K
	// L M  (the four new pixels of E)
	vec3 J = E, K = E, L = E, M = E;

	if (!(A == E && B == E && C == E && D == E && F == E && G == E && H == E && I == E)) {
		vec3 P = src(0.0, -2.0), S = src(0.0, 2.0);
		vec3 Q = src(-2.0, 0.0), R = src(2.0, 0.0);
		float Bl = luma(B), Dl = luma(D), El = luma(E), Fl = luma(F), Hl = luma(H);

		// 1:1 slope rules
		if ((D == B && D != H && D != F) && (El >= Dl || E == A) && any3(E, A, C, G) && ((El < Dl) || A != D || E != P || E != Q)) J = D;
		if ((B == F && B != D && B != H) && (El >= Bl || E == C) && any3(E, A, C, I) && ((El < Bl) || C != B || E != P || E != R)) K = B;
		if ((H == D && H != F && H != B) && (El >= Hl || E == G) && any3(E, A, G, I) && ((El < Hl) || G != H || E != S || E != Q)) L = H;
		if ((F == H && F != B && F != D) && (El >= Fl || E == I) && any3(E, C, G, I) && ((El < Fl) || I != H || E != R || E != S)) M = F;

		// intersection rules
		if ((E != F && all4(E, C, I, D, Q) && all2(F, B, H)) && (F != src(3.0, 0.0))) { K = F; M = F; }
		if ((E != D && all4(E, A, G, F, R) && all2(D, B, H)) && (D != src(-3.0, 0.0))) { J = D; L = D; }
		if ((E != H && all4(E, G, I, B, P) && all2(H, D, F)) && (H != src(0.0, 3.0))) { L = H; M = H; }
		if ((E != B && all4(E, A, C, H, S) && all2(B, D, F)) && (B != src(0.0, -3.0))) { J = B; K = B; }
		if (Bl < El && all4(E, G, H, I, S) && none4(E, A, D, C, F)) { J = B; K = B; }
		if (Hl < El && all4(E, A, B, C, P) && none4(E, D, G, I, F)) { L = H; M = H; }
		if (Fl < El && all4(E, A, D, G, Q) && none4(E, B, C, I, H)) { K = F; M = F; }
		if (Dl < El && all4(E, C, F, I, R) && none4(E, B, A, G, H)) { J = D; L = D; }

		// 2:1 slope rules
		if (H != B) {
			if (H != A && H != E && H != C) {
				if (all3(H, G, F, R) && none2(H, D, src(2.0, -1.0))) L = M;
				if (all3(H, I, D, Q) && none2(H, F, src(-2.0, -1.0))) M = L;
			}
			if (B != I && B != G && B != E) {
				if (all3(B, A, F, R) && none2(B, D, src(2.0, 1.0))) J = K;
				if (all3(B, C, D, Q) && none2(B, F, src(-2.0, 1.0))) K = J;
			}
		}
		if (F != D) {
			if (D != I && D != E && D != C) {
				if (all3(D, A, H, S) && none2(D, B, src(1.0, 2.0))) J = L;
				if (all3(D, G, B, P) && none2(D, H, src(1.0, -2.0))) L = J;
			}
			if (F != E && F != A && F != G) {
				if (all3(F, C, H, S) && none2(F, B, src(-1.0, 2.0))) K = M;
				if (all3(F, I, B, P) && none2(F, H, src(-1.0, -2.0))) M = K;
			}
		}
	}

	// which of the four this output pixel is (the texture's y goes up)
	vec2 f = fract(p);
	vec3 o = f.y >= 0.5 ? (f.x < 0.5 ? J : K) : (f.x < 0.5 ? L : M);
	gl_FragColor = vec4(o, 1.0);
}
