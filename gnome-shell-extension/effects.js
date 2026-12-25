// This file is part of Projecteur - https://github.com/gbin/Projecteur
// - See LICENSE.md and README.md
//
// GLSL effects of the spotlight overlay, ported from Projecteur's former Qt shaders.

import Clutter from 'gi://Clutter';
import Cogl from 'gi://Cogl';
import GObject from 'gi://GObject';

// -------------------------------------------------------------------------------------------------
// Signed distance helpers (in pixels) for the spot shapes, used to mask the magnified content.
// The first vertex of stars and polygons points up (screen y grows downwards).
const SHAPE_DECLARATIONS = `
const float PI = 3.14159265358979;

float sd_round_box(vec2 p, float b, float radius) {
  vec2 q = abs(p) - vec2(b - radius);
  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}

float sd_polygon(vec2 p, float r, float n) {
  float an = PI / n;
  float bn = mod(atan(p.x, -p.y), 2.0 * an) - an;
  return length(p) * cos(bn) - r * cos(an);
}

float sd_star(vec2 p, float r, float n, float inner) {
  float an = PI / n;
  float b = mod(atan(p.x, -p.y), 2.0 * an);
  b = b > an ? 2.0 * an - b : b;
  vec2 q = length(p) * vec2(sin(b), cos(b));
  vec2 a = vec2(0.0, r);
  float ri = r * cos(an) * inner;
  vec2 c = ri * vec2(sin(an), cos(an));
  vec2 edge = c - a;
  vec2 normal = normalize(vec2(-edge.y, edge.x)); // points away from the center
  return dot(q - a, normal);
}

float shape_distance(vec2 p, float shape, float r, float p1, float p2) {
  if (shape < 0.5) return length(p) - r;                    // circle
  if (shape < 1.5) return sd_round_box(p, r, r * p1);        // (rounded) square
  if (shape < 2.5) return sd_star(p, r, max(3.0, p1), p2);   // star
  return sd_polygon(p, r, max(3.0, p1));                     // n-gon
}

vec2 rotate(vec2 p, float angle) {
  float s = sin(angle);
  float c = cos(angle);
  return vec2(c * p.x + s * p.y, -s * p.x + c * p.y);
}
`;

// -------------------------------------------------------------------------------------------------
const ZOOM_DECLARATIONS = `${SHAPE_DECLARATIONS}
uniform float zoom_factor;
uniform float zoom_mode;      // 0 = smooth, 1 = text and UI, 2 = pixel perfect
uniform vec2 size_px;         // actor size in physical pixels
uniform float radius_px;      // half the spot size in physical pixels
uniform float shape;
uniform float shape_p1;
uniform float shape_p2;
uniform float rotation;       // radians

vec3 srgb_to_linear(vec3 color) {
  vec3 low = color / 12.92;
  vec3 high = pow((color + 0.055) / 1.055, vec3(2.4));
  return mix(low, high, step(vec3(0.04045), color));
}

vec3 linear_to_srgb(vec3 color) {
  vec3 low = color * 12.92;
  vec3 high = 1.055 * pow(max(color, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055;
  return mix(low, high, step(vec3(0.0031308), color));
}

vec4 unpremultiplied(vec2 position) {
  vec4 color = texture2D(cogl_sampler0, position);
  if (color.a > 0.0)
    color.rgb /= color.a;
  return color;
}

// Text and UI: bounded high-frequency boost of edges, without overshoot.
vec4 text_zoom(vec2 uv, vec2 step) {
  vec4 center_sample = unpremultiplied(uv);
  vec3 center = srgb_to_linear(center_sample.rgb);
  vec3 north = srgb_to_linear(unpremultiplied(uv - vec2(0.0, step.y)).rgb);
  vec3 south = srgb_to_linear(unpremultiplied(uv + vec2(0.0, step.y)).rgb);
  vec3 west = srgb_to_linear(unpremultiplied(uv - vec2(step.x, 0.0)).rgb);
  vec3 east = srgb_to_linear(unpremultiplied(uv + vec2(step.x, 0.0)).rgb);

  vec3 local_min = min(center, min(min(north, south), min(west, east)));
  vec3 local_max = max(center, max(max(north, south), max(west, east)));
  vec3 local_blur = (4.0 * center + north + south + west + east) / 8.0;

  const vec3 luminance = vec3(0.2126, 0.7152, 0.0722);
  float contrast = dot(local_max, luminance) - dot(local_min, luminance);
  float edge_confidence = smoothstep(0.015, 0.18, contrast);
  vec3 enhanced = clamp(center + (center - local_blur) * (1.25 * edge_confidence),
                        local_min, local_max);

  vec3 color = linear_to_srgb(clamp(enhanced, 0.0, 1.0));
  return vec4(color * center_sample.a, center_sample.a);
}
`;

const ZOOM_CODE = `
vec2 uv = cogl_tex_coord_in[0].st;
vec2 p = rotate((uv - 0.5) * size_px, rotation);
float d = shape_distance(p, shape, radius_px, shape_p1, shape_p2);
float mask = 1.0 - smoothstep(-0.75, 0.75, d);

// Magnify around the center of the actor, which shows the area under the pointer at 1:1.
vec2 source = 0.5 + (uv - 0.5) / zoom_factor;
vec4 color;
if (zoom_mode > 1.5) {
  source = (floor(source * size_px) + 0.5) / size_px;
  color = texture2D(cogl_sampler0, source);
} else if (zoom_mode > 0.5) {
  color = text_zoom(source, (1.0 / size_px) / zoom_factor);
} else {
  color = texture2D(cogl_sampler0, source);
}
cogl_color_out = color * mask * cogl_color_in.a;
`;

/**
 * Magnifies the content of the actor around its center and masks it with the spot shape.
 */
export const ZoomEffect = GObject.registerClass(
class ProjecteurZoomEffect extends Clutter.ShaderEffect {
    vfunc_get_static_snippet() {
        const snippet = Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT, ZOOM_DECLARATIONS, null);
        snippet.set_replace(ZOOM_CODE);
        return snippet;
    }

    /**
     * @param {object} params - zoom, mode, sizePx [w, h], radiusPx, shape (from shapes.js)
     */
    update({zoom, mode, sizePx, radiusPx, shape}) {
        const modes = {smooth: 0, text: 1, pixel: 2};
        let p1 = 0, p2 = 0;
        if (shape.name === 'square') {
            p1 = shape.squareRadius;
        } else if (shape.name === 'star') {
            p1 = shape.starPoints;
            p2 = shape.starInnerRadius;
        } else if (shape.name === 'ngon') {
            p1 = shape.ngonSides;
        }

        this.set_uniform_float('zoom_factor', 1, [zoom]);
        this.set_uniform_float('zoom_mode', 1, [modes[mode] ?? 0]);
        this.set_uniform_float('size_px', 2, sizePx);
        this.set_uniform_float('radius_px', 1, [radiusPx]);
        this.set_uniform_float('shape', 1, [shape.id]);
        this.set_uniform_float('shape_p1', 1, [p1]);
        this.set_uniform_float('shape_p2', 1, [p2]);
        this.set_uniform_float('rotation', 1, [shape.rotation * Math.PI / 180]);
        this.queue_repaint();
    }
});

// -------------------------------------------------------------------------------------------------
const DIFFUSE_DOT_DECLARATIONS = `
uniform vec2 output_size;
uniform float dot_size;
uniform float time;
uniform vec4 dot_color;

float hash(vec2 position) {
  vec3 p = fract(vec3(position.xyx) * 0.1031);
  p += dot(p, p.yzx + 33.33);
  return fract((p.x + p.y) * p.z);
}
`;

const DIFFUSE_DOT_CODE = `
vec2 pixel = cogl_tex_coord_in[0].st * output_size;
vec2 center = output_size * 0.5;
float radius = max(1.5, dot_size * 0.5);
float distance_from_center = length(pixel - center);

float frame = floor(time * 32.0);
float fine_noise = hash(floor(pixel * 0.8) + frame * vec2(7.0, 13.0));
float slow_noise = hash(floor(pixel * 0.32) + floor(time * 15.0));
float core_pulse = 0.88 + 0.12 * sin(time * 37.0 + fine_noise * 6.28318);

float core = (1.0 - smoothstep(radius * 0.62, radius, distance_from_center)) * core_pulse;
float haze = exp(-0.5 * pow(distance_from_center / (radius * 1.45), 2.0)) * 0.42;
float speckle = pow(fine_noise, 9.0) * slow_noise
              * exp(-0.5 * pow(distance_from_center / (radius * 1.9), 2.0)) * 0.8;
float alpha = clamp(max(core, haze) + speckle, 0.0, 1.0) * dot_color.a * cogl_color_in.a;

cogl_color_out = vec4(dot_color.rgb * alpha, alpha);
`;

/** An animated, laser-like diffuse dot. */
export const DiffuseDotEffect = GObject.registerClass(
class ProjecteurDiffuseDotEffect extends Clutter.ShaderEffect {
    vfunc_get_static_snippet() {
        const snippet = Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT, DIFFUSE_DOT_DECLARATIONS, null);
        snippet.set_replace(DIFFUSE_DOT_CODE);
        return snippet;
    }

    update({outputSize, dotSize, color, time}) {
        this.set_uniform_float('output_size', 2, outputSize);
        this.set_uniform_float('dot_size', 1, [dotSize]);
        this.set_uniform_float('dot_color', 4, color);
        this.set_uniform_float('time', 1, [time]);
        this.queue_repaint();
    }

    setTime(time) {
        this.set_uniform_float('time', 1, [time]);
        this.queue_repaint();
    }
});

// -------------------------------------------------------------------------------------------------
export const TRAIL_POINTS = 7;

const DOT_TRAIL_DECLARATIONS = `
uniform vec2 output_size;
uniform float dot_size;
uniform vec4 dot_color;
uniform vec2 point0;
uniform vec2 point1;
uniform vec2 point2;
uniform vec2 point3;
uniform vec2 point4;
uniform vec2 point5;
uniform vec2 point6;

float segment_distance(vec2 pixel, vec2 start, vec2 end) {
  vec2 segment = end - start;
  float length_squared = dot(segment, segment);
  float amount = length_squared > 0.001
    ? clamp(dot(pixel - start, segment) / length_squared, 0.0, 1.0)
    : 0.0;
  return length(pixel - (start + amount * segment));
}

float trail_segment(vec2 pixel, vec2 start, vec2 end, float opacity) {
  float radius = max(1.0, dot_size * 0.42);
  float coverage = 1.0 - smoothstep(radius * 0.25, radius, segment_distance(pixel, start, end));
  return coverage * opacity;
}
`;

const DOT_TRAIL_CODE = `
vec2 pixel = cogl_tex_coord_in[0].st * output_size;
float alpha = 0.0;
alpha = max(alpha, trail_segment(pixel, point0, point1, 0.58));
alpha = max(alpha, trail_segment(pixel, point1, point2, 0.46));
alpha = max(alpha, trail_segment(pixel, point2, point3, 0.34));
alpha = max(alpha, trail_segment(pixel, point3, point4, 0.24));
alpha = max(alpha, trail_segment(pixel, point4, point5, 0.15));
alpha = max(alpha, trail_segment(pixel, point5, point6, 0.08));
alpha *= dot_color.a * cogl_color_in.a;

cogl_color_out = vec4(dot_color.rgb * alpha, alpha);
`;

/** A short fading trail behind the laser dot. */
export const DotTrailEffect = GObject.registerClass(
class ProjecteurDotTrailEffect extends Clutter.ShaderEffect {
    vfunc_get_static_snippet() {
        const snippet = Cogl.Snippet.new(Cogl.SnippetHook.FRAGMENT, DOT_TRAIL_DECLARATIONS, null);
        snippet.set_replace(DOT_TRAIL_CODE);
        return snippet;
    }

    /**
     * @param {object} params - outputSize [w, h], dotSize, color [r, g, b, a], points: Array of
     *   TRAIL_POINTS [x, y] pairs relative to the actor
     */
    update({outputSize, dotSize, color, points}) {
        this.set_uniform_float('output_size', 2, outputSize);
        this.set_uniform_float('dot_size', 1, [dotSize]);
        this.set_uniform_float('dot_color', 4, color);
        points.forEach((point, i) => this.set_uniform_float(`point${i}`, 2, point));
        this.queue_repaint();
    }
});
