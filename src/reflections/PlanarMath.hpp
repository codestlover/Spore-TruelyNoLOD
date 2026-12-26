
#pragma once
#include <cmath>

namespace WaterReflections::PlanarMath {
struct Mirror {
    float plane[4];
    float clip[4];
    float camera[16];
};

inline float Dot(const float* a, const float* b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

inline bool MirrorCamera(const float* camera, float radius, Mirror& out) {
    const float* eye = camera + 12;
    const float* forward = camera + 4;
    float eye2 = Dot(eye, eye);
    if (!std::isfinite(eye2) || !(radius > 1) || eye2 <= (radius + 0.05f) * (radius + 0.05f))
        return false;
    float eyeLength = std::sqrt(eye2);
    float nadir[3] = {eye[0] / eyeLength, eye[1] / eyeLength, eye[2] / eyeLength};
    float horizon = std::acos(radius / eyeLength);
    float height = eyeLength - radius;
    float inside = (2 * radius * height + height * height) / (4 * radius) * 1.1f;
    float limitCosine = (radius + inside) / eyeLength;
    float limit = limitCosine < 1 ? std::acos(limitCosine) : 0;
    float b = Dot(eye, forward);
    float discriminant = b * b - eye2 + radius * radius;
    float distance = discriminant >= 0 ? -b - std::sqrt(discriminant) : -1;
    float normal[3], angle = limit;
    bool anchored = false;
    if (distance > 0) {
        for (unsigned i = 0; i < 3; ++i)
            normal[i] = (eye[i] + distance * forward[i]) / radius;
        float cosine = Dot(normal, nadir);
        angle = std::acos(cosine < 1 ? cosine : 1);
        anchored = angle <= limit;
    }
    if (!anchored) {
        float along = Dot(forward, nadir);
        float tangent[3] = {forward[0] - along * nadir[0], forward[1] - along * nadir[1],
                            forward[2] - along * nadir[2]};
        float length = std::sqrt(Dot(tangent, tangent));
        if (length < 1.0e-4f) {
            for (unsigned i = 0; i < 3; ++i)
                normal[i] = nadir[i];
            angle = 0;
        } else {
            float c = std::cos(limit), s = std::sin(limit) / length;
            for (unsigned i = 0; i < 3; ++i)
                normal[i] = c * nadir[i] + s * tangent[i];
            angle = limit;
        }
    }
    float length = std::sqrt(Dot(normal, normal));
    if (!std::isfinite(length) || length < 0.5f)
        return false;
    for (unsigned i = 0; i < 3; ++i)
        out.plane[i] = out.clip[i] = normal[i] / length;
    out.plane[3] = -radius;
    float reach = angle + horizon;
    out.clip[3] = -radius * (reach < 1.4f ? std::cos(reach) : std::cos(1.4f));
    for (unsigned row = 0; row < 4; ++row) {
        float d = Dot(camera + row * 4, out.plane) + (row == 3 ? out.plane[3] : 0);
        float sign = row == 0 ? -1.0f : 1.0f;
        for (unsigned col = 0; col < 3; ++col)
            out.camera[row * 4 + col] = sign * (camera[row * 4 + col] - 2 * d * out.plane[col]);
        out.camera[row * 4 + 3] = camera[row * 4 + 3];
    }
    return true;
}

inline void EffectPlane(const Mirror& mirror, float radius, float plane[4]) {
    const float* axis = mirror.camera + 4;
    const float* eye = mirror.camera + 12;
    float along = Dot(eye, axis), inside = along * along + radius * radius - Dot(eye, eye);
    float water = std::sqrt(inside > 0 ? inside : 0) - along;
    for (unsigned i = 0; i < 3; ++i)
        plane[i] = axis[i];
    plane[3] = along + water * 1.25f;
}

struct WaterPoints {
    static constexpr unsigned Columns = 9, Rows = 10, Count = Columns * Rows;
    float surface[Count][3], ray[Count][3];
    unsigned count;
};

inline void FindWaterPoints(const float* camera, const float window[2], float radius, WaterPoints& out) {
    out.count = 0;
    const float* eye = camera + 12;
    const float c = Dot(eye, eye) - radius * radius;
    float direction[3];
    auto meet = [&](float x, float y) {
        for (unsigned i = 0; i < 3; ++i)
            direction[i] = camera[4 + i] + camera[i] * x * window[0] + camera[8 + i] * y * window[1];
        float length = std::sqrt(Dot(direction, direction));
        for (float& value : direction)
            value /= length;
        float b = Dot(eye, direction), discriminant = b * b - c;
        return discriminant >= 0 && b < 0 ? -b - std::sqrt(discriminant) : -1.0f;
    };
    auto add = [&](float distance) {
        float* point = out.surface[out.count];
        float* ray = out.ray[out.count];
        for (unsigned i = 0; i < 3; ++i)
            point[i] = eye[i] + direction[i] * distance;
        float along = Dot(direction, point) / (radius * radius);
        for (unsigned i = 0; i < 3; ++i)
            ray[i] = direction[i] - 2 * along * point[i];
        ++out.count;
    };
    auto addEdge = [&](float x, float wet, float dry) {
        for (unsigned i = 0; i < 12; ++i) {
            float middle = (wet + dry) * 0.5f;
            (meet(x, middle) > 0 ? wet : dry) = middle;
        }
        float distance = meet(x, wet);
        if (distance > 0)
            add(distance);
    };
    for (unsigned column = 0; column < WaterPoints::Columns; ++column) {
        float x = 2.0f * column / (WaterPoints::Columns - 1) - 1, last = 0;
        bool wet = false;
        for (unsigned row = 0; row + 1 < WaterPoints::Rows; ++row) {
            float y = 2.0f * row / (WaterPoints::Rows - 2) - 1, distance = meet(x, y);
            bool now = distance > 0;
            if (row && now != wet)
                addEdge(x, now ? y : last, now ? last : y);
            if (now)
                add(meet(x, y));
            wet = now;
            last = y;
        }
    }
}

inline void FitView(const float* camera, const WaterPoints& points, float radius, const float least[2], float growth,
                    float* fitted, float window[2]) {
    constexpr float Reach[] = {0, 0.12f, 0.5f}, Border = 0.9f, HalfPi = 1.5707963f;
    const float* eye = camera + 12;
    float offset[3];
    auto place = [&](unsigned i, float reach) {
        for (unsigned k = 0; k < 3; ++k)
            offset[k] = points.surface[i][k] + points.ray[i][k] * reach * radius - eye[k];
    };
    const float span = 2 * std::atan(least[1] * growth * Border);
    float low = 0, high = 0;
    bool started = false;
    for (float reach : Reach) {
        float bottom = low, top = high;
        for (unsigned i = 0; i < points.count; ++i) {
            place(i, reach);
            float angle = std::atan2(Dot(offset, camera + 8), Dot(offset, camera + 4));
            if (angle < -HalfPi)
                angle += 4 * HalfPi;
            if (!started)
                bottom = top = angle;
            started = true;
            bottom = angle < bottom ? angle : bottom;
            top = angle > top ? angle : top;
        }
        if (reach == 0) {
            // Water too wide for the window keeps its near side, as far down as a view of 1.2 times the screen.
            low = -std::atan(least[1] * 1.2f);
            low = low > top - span ? top - span : low;
            low = low < bottom ? bottom : low;
            high = low + span < top ? low + span : top;
            continue;
        }
        float room = span - (high - low), wanted = (low - bottom) + (top - high);
        float share = wanted > room ? room / wanted : 1;
        low -= (low - bottom) * share;
        high += (top - high) * share;
    }
    const float turn = (low + high) * 0.5f, c = std::cos(turn), s = std::sin(turn);
    for (unsigned i = 0; i < 16; ++i)
        fitted[i] = camera[i];
    for (unsigned i = 0; i < 3; ++i) {
        fitted[4 + i] = camera[4 + i] * c + camera[8 + i] * s;
        fitted[8 + i] = camera[8 + i] * c - camera[4 + i] * s;
    }
    window[1] = std::tan((high - low) * 0.5f) / Border;
    window[0] = 0;
    for (float reach : Reach)
        for (unsigned i = 0; i < points.count; ++i) {
            place(i, reach);
            float depth = Dot(offset, fitted + 4);
            if (depth <= 0 || std::fabs(Dot(offset, fitted + 8)) > depth * window[1])
                continue;
            float side = std::fabs(Dot(offset, fitted)) / (depth * Border);
            window[0] = side > window[0] ? side : window[0];
        }
    for (unsigned i = 0; i < 2; ++i) {
        window[i] = window[i] < least[i] * growth ? window[i] : least[i] * growth;
        window[i] = window[i] > least[i] ? window[i] : least[i];
    }
}

inline void Multiply(const float* a, const float* b, float* result) {
    for (unsigned row = 0; row < 4; ++row)
        for (unsigned col = 0; col < 4; ++col) {
            result[row * 4 + col] = 0;
            for (unsigned k = 0; k < 4; ++k)
                result[row * 4 + col] += a[row * 4 + k] * b[k * 4 + col];
        }
}

inline bool Inverse(const float* matrix, float* inverse) {
    double a[4][8]{};
    for (unsigned row = 0; row < 4; ++row) {
        for (unsigned col = 0; col < 4; ++col) {
            if (!std::isfinite(matrix[row * 4 + col]))
                return false;
            a[row][col] = matrix[row * 4 + col];
        }
        a[row][row + 4] = 1;
    }
    for (unsigned col = 0; col < 4; ++col) {
        unsigned pivot = col;
        for (unsigned row = col + 1; row < 4; ++row)
            if (std::fabs(a[row][col]) > std::fabs(a[pivot][col]))
                pivot = row;
        if (!(std::fabs(a[pivot][col]) >= 1.0e-12))
            return false;
        for (unsigned k = 0; k < 8; ++k) {
            double swap = a[col][k];
            a[col][k] = a[pivot][k];
            a[pivot][k] = swap;
        }
        double divisor = a[col][col];
        for (unsigned k = 0; k < 8; ++k)
            a[col][k] /= divisor;
        for (unsigned row = 0; row < 4; ++row) {
            if (row == col)
                continue;
            double scale = a[row][col];
            for (unsigned k = 0; k < 8; ++k)
                a[row][k] -= scale * a[col][k];
        }
    }
    for (unsigned row = 0; row < 4; ++row)
        for (unsigned col = 0; col < 4; ++col)
            inverse[row * 4 + col] = float(a[row][col + 4]);
    return true;
}

inline bool ClipPlaneFromInverse(const float viewProjectionInverse[16], const float plane[4], float clip[4]) {
    float largest = 0;
    for (unsigned row = 0; row < 4; ++row) {
        clip[row] = 0;
        for (unsigned col = 0; col < 4; ++col)
            clip[row] += viewProjectionInverse[row * 4 + col] * plane[col];
        float magnitude = std::fabs(clip[row]);
        if (!std::isfinite(magnitude))
            return false;
        if (magnitude > largest)
            largest = magnitude;
    }
    if (!std::isfinite(largest) || largest < 1.0e-12f)
        return false;
    for (unsigned i = 0; i < 4; ++i)
        clip[i] /= largest;
    return true;
}

inline bool ClipPlane(const float* viewProjection, const float* plane, float* clip) {
    float inverse[16];
    if (!Inverse(viewProjection, inverse))
        return false;
    return ClipPlaneFromInverse(inverse, plane, clip);
}

inline bool ChunkPlane(const float centerDir[3], float u0, float v0, float u1, float v1, float radius,
                       float outPlane[4]) {
    if (!std::isfinite(radius) || !(radius > 1.0f))
        return false;
    if (!std::isfinite(u0) || !std::isfinite(v0) || !std::isfinite(u1) || !std::isfinite(v1))
        return false;
    if (u0 < 0.0f || u1 > 1.0f || !(u0 < u1) || v0 < 0.0f || v1 > 1.0f || !(v0 < v1))
        return false;
    if (!std::isfinite(centerDir[0]) || !std::isfinite(centerDir[1]) || !std::isfinite(centerDir[2]))
        return false;
    float len2 = Dot(centerDir, centerDir);
    if (!std::isfinite(len2))
        return false;
    float len = std::sqrt(len2);
    if (!std::isfinite(len) || !(len > 0.5f))
        return false;
    float am = u0 + u1 - 1.0f;
    float bm = v0 + v1 - 1.0f;
    float centerLen = std::sqrt(am * am + bm * bm + 1.0f);
    float cx = am / centerLen;
    float cy = bm / centerLen;
    float cz = 1.0f / centerLen;
    float minCos = 1.0f;
    const float us[2] = {u0, u1};
    const float vs[2] = {v0, v1};
    for (float u : us) {
        float a = 2.0f * u - 1.0f;
        for (float v : vs) {
            float b = 2.0f * v - 1.0f;
            float cornerLen = std::sqrt(a * a + b * b + 1.0f);
            float cosine = (a * cx + b * cy + cz) / cornerLen;
            if (cosine < minCos)
                minCos = cosine;
        }
    }
    if (!std::isfinite(minCos) || !(minCos > 0.1f))
        return false;
    outPlane[0] = centerDir[0] / len;
    outPlane[1] = centerDir[1] / len;
    outPlane[2] = centerDir[2] / len;
    outPlane[3] = -radius * minCos;
    return true;
}
}

