/*
   "Sharp" for mGBA-Link: the game's pixels as sharp squares at any window size - like nearest
   neighbour, but the one output pixel at each edge between two game pixels is mixed (instead of
   some columns/rows being a pixel wider than others). Nothing about the shapes is changed, so
   nothing flickers when the picture moves (unlike MMPX). The idea of "sharp bilinear"
   (public domain, Themaister / rsn8887). GPL-3.0-or-later.
*/
varying vec2 texCoord;
uniform sampler2D tex;
uniform vec2 texSize;

void main() {
	// (with the OpenGL renderer at a higher resolution the picture comes in as blocks of n x n)
	float n = 1.0;
	float k = floor(texSize.x / 240.0 + 0.5);
	if (k >= 2.0 && abs(texSize.x - 240.0 * k) < 0.5) n = k;
	vec2 native = texSize / n;
	vec2 texel = texCoord * native;
#ifdef GL_ES
	vec2 scale = vec2(4.0);
#else
	vec2 scale = 1.0 / max(abs(vec2(dFdx(texel.x), dFdy(texel.y))), vec2(0.0001));
#endif
	vec2 base = floor(texel);
	vec2 s = fract(texel) - 0.5;
	vec2 range = max(vec2(0.0), 0.5 - 0.5 / scale);
	vec2 f = (s - clamp(s, -range, range)) * scale + 0.5;
	gl_FragColor = vec4(texture2D(tex, (base + f) / native).rgb, 1.0);
}
