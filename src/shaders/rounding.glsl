#ifndef ROUNDING_GLSL
#define ROUNDING_GLSL
// hyprcyber override of Hyprland v0.57.0 rounding.glsl
// smoothing constant for the edge: more = blurrier, but smoother
#define M_PI               3.1415926535897932384626433832795
#define SMOOTHING_CONSTANT (M_PI / 5.34665792551)

// keep in sync with CHAMFER_POWER_* in main.cpp
#define CHAMFER_POWER_STEP 1024.0
#define CHAMFER_SQRT2      1.4142135623730951
#define CHAMFER_INV_SQRT2  0.7071067811865476
#define CHAMFER_TL         1
#define CHAMFER_TR         2
#define CHAMFER_BR         4
#define CHAMFER_BL         8

// Corner mask encoded by the plugin as roundingPower = 1 + mask / 1024, or -1 if not ours.
int chamferMask(float roundingPower) {
    if (roundingPower <= 1.0 || roundingPower >= 1.02)
        return -1;

    float m = (roundingPower - 1.0) * CHAMFER_POWER_STEP;
    float r = floor(m + 0.5);

    if (abs(m - r) > 0.05 || r < 1.0 || r > 15.0)
        return -1;

    return int(r);
}

// p is relative to the box top-left, y grows downwards
bool chamferCorner(vec2 p, vec2 size, int mask) {
    bool right  = p.x > size.x * 0.5;
    bool bottom = p.y > size.y * 0.5;
    int  bit    = bottom ? (right ? CHAMFER_BR : CHAMFER_BL) : (right ? CHAMFER_TR : CHAMFER_TL);
    return (mask & bit) != 0;
}

float chamferClampLeg(vec2 size, float leg) {
    return clamp(leg, 0.0, 0.5 * min(size.x, size.y));
}

// Signed distance to the diagonal of the nearest corner, positive = cut away.
float chamferDist(vec2 p, vec2 size, float leg) {
    vec2 d = min(p, size - p);
    return (chamferClampLeg(size, leg) - d.x - d.y) * CHAMFER_INV_SQRT2;
}

// Exact signed distance to a box with the nearest corner chamfered by leg.
float chamferBoxSDF(vec2 p, vec2 size, float leg) {
    vec2  h = size * 0.5;
    vec2  q = abs(p - h);
    vec2  e = q - h;

    float box = length(max(e, 0.0)) + min(max(e.x, e.y), 0.0);

    leg = chamferClampLeg(size, leg);
    if (leg <= 0.0)
        return box;

    vec2  a  = vec2(h.x - leg, h.y);
    vec2  b  = vec2(h.x, h.y - leg);
    vec2  ba = b - a;
    float t  = clamp(dot(q - a, ba) / dot(ba, ba), 0.0, 1.0);

    float dDiag  = length(q - a - ba * t);
    float dTop   = length(vec2(max(q.x - a.x, 0.0), q.y - h.y));
    float dRight = length(vec2(q.x - h.x, max(q.y - b.y, 0.0)));
    float ud     = min(dDiag, min(dTop, dRight));

    bool  inside = e.x <= 0.0 && e.y <= 0.0 && (q.x + q.y) <= (h.x + h.y - leg);
    return inside ? -ud : ud;
}

float distanceWithRounding(vec2 coords, float roundingPower) {
    return pow(pow(coords.x, roundingPower) + pow(coords.y, roundingPower), 1.0 / roundingPower);
}

vec4 rounding(vec4 color, float radius, float roundingPower, vec2 topLeft, vec2 fullSize) {
    int mask = chamferMask(roundingPower);
    if (mask > 0) {
        vec2 p = gl_FragCoord.xy - topLeft;

        if (chamferCorner(p, fullSize, mask)) {
            float d = chamferDist(p, fullSize, radius);

            if (d >= 0.5)
                discard;

            color *= clamp(0.5 - d, 0.0, 1.0);
        }

        return color;
    }

    vec2 pixCoord = vec2(gl_FragCoord);
    pixCoord -= topLeft + fullSize * 0.5;
    pixCoord *= vec2(lessThan(pixCoord, vec2(0.0))) * -2.0 + 1.0;
    pixCoord -= fullSize * 0.5 - radius;
    pixCoord += vec2(1.0, 1.0) / fullSize; // center the pix don't make it top-left

    if (pixCoord.x + pixCoord.y > radius) {
        float dist = distanceWithRounding(pixCoord, roundingPower);

        if (dist > radius + SMOOTHING_CONSTANT)
            discard;

        float normalized = 1.0 - smoothstep(0.0, 1.0, (dist - radius + SMOOTHING_CONSTANT) / (SMOOTHING_CONSTANT * 2.0));

        color *= normalized;
    }

    return color;
}
#endif
