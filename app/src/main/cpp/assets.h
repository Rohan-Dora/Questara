// Loads .qasset files exported from Blockbench ("Export for Questara") and draws them.
// Included by game.cpp inside its namespace, after the world helpers.

enum Kind : uint8_t { KIND_BLOCK, KIND_MOB, KIND_WEAPON };
enum Flag : uint8_t { F_SOLID = 1, F_GLOW = 2, F_TRANSLUCENT = 4, F_FULL = 16 };
constexpr int STRIDE = 9; // x y z, u v, swing pivotY pivotZ, shade

struct Buffer { GLuint vao = 0, vbo = 0; int count = 0; };
struct Asset {
    std::string name;
    uint8_t kind = 0, flags = 0;
    int frames = 1, frameMs = 100;
    float x0 = 0, x1 = 0, z0 = 0, z1 = 0, top = 0.5f; // model bounds
    std::vector<float> quads; // 4 vertices per quad, STRIDE floats each
    GLuint tex = 0;
    Buffer world; // every placed copy of a block, or the mob / weapon model
    Buffer hand;  // one copy of a block, for holding it
};
struct Placed { int x, y, z, asset; };
struct Mob { int asset; V3 pos; float yaw, timer = 0, walk = 0; int hp = 10; float cool = 0, vy = 0, amp = 0, angry = 0, stuck = 0, plan = 0; std::vector<std::pair<int, int>> path; };

std::vector<Asset> assets;
std::vector<Placed> placed;
std::vector<Mob> mobs;
std::vector<int> holdable; // blocks and weapons the player can take in hand
int held = -1, inv[256], hp = 20, food = 20;
int find(const char* n) { for (size_t i = 0; i < assets.size(); i++) if (assets[i].name == n) return i; return -1; }
bool placedDirty = true;
float gameTime = 0, swingTime = 1;
GLuint assetProg = 0;

int assetAt(int x, int y, int z) {
    return inside(x, y, z) && world[x][y][z] >= CUSTOM ? world[x][y][z] - CUSTOM : -1;
}

void upload(Buffer& a, const std::vector<float>& quads) {
    std::vector<float> out;
    out.reserve(quads.size() / 4 * 6);
    const int order[6] = {0, 1, 2, 0, 2, 3};
    for (size_t q = 0; q < quads.size(); q += 4 * STRIDE)
        for (int i : order) {
            const float* v = &quads[q + i * STRIDE];
            out.insert(out.end(), v, v + STRIDE);
        }
    if (!a.vao) { glGenVertexArrays(1, &a.vao); glGenBuffers(1, &a.vbo); }
    glBindVertexArray(a.vao);
    glBindBuffer(GL_ARRAY_BUFFER, a.vbo);
    glBufferData(GL_ARRAY_BUFFER, out.size() * sizeof(float), out.data(), GL_STATIC_DRAW);
    const int size[4] = {3, 2, 3, 1}, off[4] = {0, 3, 5, 8};
    for (int i = 0; i < 4; i++) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, size[i], GL_FLOAT, GL_FALSE, STRIDE * sizeof(float), (void*)(off[i] * sizeof(float)));
    }
    a.count = (int)out.size() / STRIDE;
    glBindVertexArray(0);
}

// Simple directional shade from the face normal, so no lighting data is needed in the file
float faceShade(const float* q) {
    float ax = q[STRIDE] - q[0], ay = q[STRIDE + 1] - q[1], az = q[STRIDE + 2] - q[2];
    float bx = q[2 * STRIDE] - q[0], by = q[2 * STRIDE + 1] - q[1], bz = q[2 * STRIDE + 2] - q[2];
    float nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
    float len = std::sqrt(nx * nx + ny * ny + nz * nz);
    if (len <= 0) return 1;
    return ny / len > 0.5f ? 1.0f : ny / len < -0.5f ? 0.55f : 0.65f + 0.17f * std::fabs(nz / len);
}

bool loadAsset(const std::string& name, const uint8_t* d, size_t size) {
    if (size < 18 || std::memcmp(d, "QSA1", 4)) return false;
    auto u16 = [&](int at) { return d[at] | d[at + 1] << 8; };
    Asset a;
    a.name = name;
    a.kind = d[4]; a.flags = d[5]; a.frames = std::max(1, (int)d[6]);
    a.frameMs = std::max(1, u16(8));
    for (const char* p : {"tall_grass", "fiber_plant", "flower", "sunbell", "berry_bush", "torch"}) if (name == p) a.flags &= ~F_SOLID;
    int w = u16(10), h = u16(12);
    uint32_t quads = u16(14) | (uint32_t)u16(16) << 16;
    size_t verts = (size_t)quads * 4, pixels = (size_t)w * h * a.frames * 4;
    GLint maxSize = 2048;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
    if (a.kind > KIND_WEAPON || !quads || quads > 100000 || !w || !h || w > maxSize || h * a.frames > maxSize
        || size != 18 + verts * 32 + pixels) return false;
    a.quads.reserve(verts * STRIDE);
    for (size_t i = 0; i < verts; i++) {
        float v[8];
        std::memcpy(v, d + 18 + i * 32, 32);
        a.quads.insert(a.quads.end(), v, v + 8);
        a.quads.push_back(1);
    }
    for (size_t q = 0; q < a.quads.size(); q += 4 * STRIDE) {
        float shade = faceShade(&a.quads[q]);
        for (int i = 0; i < 4; i++) a.quads[q + i * STRIDE + 8] = shade;
    }
    for (size_t i = 0; i < a.quads.size(); i += STRIDE) {
        a.x0 = std::min(a.x0, a.quads[i]); a.x1 = std::max(a.x1, a.quads[i]); a.top = std::max(a.top, a.quads[i + 1]);
        a.z0 = std::min(a.z0, a.quads[i + 2]); a.z1 = std::max(a.z1, a.quads[i + 2]);
    }
    glGenTextures(1, &a.tex);
    glBindTexture(GL_TEXTURE_2D, a.tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h * a.frames, 0, GL_RGBA, GL_UNSIGNED_BYTE, d + 18 + verts * 32);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // Placed blocks and the held item refer to assets by index
    if (a.kind != KIND_MOB && assets.size() < 256 - CUSTOM) {
        holdable.push_back((int)assets.size());
        if (held < 0) held = 0;
    }
    upload(a.kind == KIND_BLOCK ? a.hand : a.world, a.quads);
    assets.push_back(std::move(a));
    return true;
}

// Merges every placed copy of each block into one buffer, skipping hidden faces
void buildPlaced() {
    for (int id = 0; id < (int)assets.size(); id++) {
        Asset& a = assets[id];
        if (a.kind != KIND_BLOCK) continue;
        std::vector<float> out;
        for (const Placed& p : placed) {
            if (p.asset != id) continue;
            for (size_t q = 0; q < a.quads.size(); q += 4 * STRIDE) {
                const float* v = &a.quads[q];
                bool hidden = false;
                for (int axis = 0; axis < 3 && !hidden; axis++)
                    for (int side = 0; side < 2 && !hidden; side++) {
                        bool onEdge = true;
                        for (int i = 0; i < 4; i++) onEdge &= std::fabs(v[i * STRIDE + axis] - side) < 0.001f;
                        if (!onEdge) continue;
                        int n[3] = {p.x, p.y, p.z};
                        n[axis] += side ? 1 : -1;
                        hidden = opaque(n[0], n[1], n[2]) || ((a.flags & F_TRANSLUCENT) && assetAt(n[0], n[1], n[2]) == id);
                    }
                if (hidden) continue;
                for (int i = 0; i < 4; i++) {
                    size_t at = out.size();
                    out.insert(out.end(), v + i * STRIDE, v + (i + 1) * STRIDE);
                    out[at] += p.x; out[at + 1] += p.y; out[at + 2] += p.z;
                }
            }
        }
        upload(a.world, out);
    }
    placedDirty = false;
}

int surface(int x, int z) {
    int y = H - 1;
    while (y > 0 && !solid(x, y, z)) y--;
    return y + 1;
}

// True if the whole rotated body is clear of blocks
bool fits(const Asset& a, V3 p, float yaw) {
    float s = std::sin(yaw), c = std::cos(yaw), w = (a.x1 - a.x0) * 0.9f, l = (a.z1 - a.z0) * 0.9f;
    int nx = 1 + (int)(w / 0.5f), nz = 1 + (int)(l / 0.5f);
    for (int i = 0; i <= nx; i++) for (int j = 0; j <= nz; j++) {
        float lx = (a.x0 + a.x1 - w) / 2 + w * i / nx, lz = (a.z0 + a.z1 - l) / 2 + l * j / nz;
        float x = p.x + c * lx - s * lz, z = p.z + s * lx + c * lz;
        if (x < 1 || z < 1 || x > W - 1 || z > W - 1) return false;
        for (int y = (int)std::floor(p.y + 0.001f); y <= (int)std::floor(p.y + a.top * 0.9f); y++)
            if (solid((int)x, y, (int)z)) return false;
    }
    return true;
}

bool stand(int x, int y, int z, int tall, bool wide) {
    if (x < 1 || z < 1 || x >= W - 1 || z >= W - 1 || y < 1 || !solid(x, y - 1, z)) return false;
    for (int k = 0; k < tall; k++) {
        if (solid(x, y + k, z)) return false;
        if (wide && (solid(x + 1, y + k + 1, z) || solid(x - 1, y + k + 1, z) || solid(x, y + k + 1, z + 1) || solid(x, y + k + 1, z - 1))) return false;
    }
    return true;
}

// Breadth-first search around the mob; heads for the reachable cell closest to the target
void findPath(Mob& m, float tx, float tz) {
    const Asset& a = assets[m.asset];
    const int tall = std::max(1, (int)std::ceil(a.top * 0.9f)), R = 16, N = 2 * R + 1;
    const bool wide = a.x1 - a.x0 > 1.1f;
    int ox = (int)m.pos.x - R, oz = (int)m.pos.z - R, start = R * N + R, best = start;
    std::vector<int> from(N * N, -1), high(N * N, 0), q{start};
    from[start] = start; high[start] = (int)std::floor(m.pos.y + 0.5f);
    float bestD = 1e9f;
    for (size_t head = 0; head < q.size(); head++) {
        int cur = q[head], cx = cur / N, cz = cur % N, h = high[cur];
        float ex = ox + cx + 0.5f - tx, ez = oz + cz + 0.5f - tz;
        if (ex * ex + ez * ez < bestD) { bestD = ex * ex + ez * ez; best = cur; }
        auto level = [&](int x, int z) {
            for (int y = h + 1; y >= h - 2; y--) if (stand(ox + x, y, oz + z, tall, wide)) return y;
            return -1;
        };
        for (int dx = -1; dx <= 1; dx++) for (int dz = -1; dz <= 1; dz++) {
            int x = cx + dx, z = cz + dz;
            if (x < 0 || z < 0 || x >= N || z >= N || from[x * N + z] >= 0) continue;
            int y = level(x, z);
            if (y < 0 || (dx && dz && (level(x, cz) < 0 || level(cx, z) < 0))) continue; // no corner cutting
            from[x * N + z] = cur; high[x * N + z] = y; q.push_back(x * N + z);
        }
    }
    m.path.clear();
    for (int c = best; c != start; c = from[c]) m.path.push_back({ox + c / N, oz + c % N}); // next step is at the back
}

void spawnMobs() {
    mobs.clear();
    int n = 0;
    for (int id = 0; id < (int)assets.size(); id++) {
        if (assets[id].kind != KIND_MOB) continue;
        for (int i = 0; i < 3 && mobs.size() < 24; i++, n++)
            for (int t = 0; t < 40; t++) {
                float angle = (n + t) * 2.4f, dist = 8 + (n * 3 + t) % 14;
                float x = 64.5f + std::sin(angle) * dist, z = 64.5f - std::cos(angle) * dist;
                Mob m{id, {x, (float)surface((int)x, (int)z), z}, angle};
                if (!fits(assets[id], m.pos, angle)) continue;
                if (assets[id].name == "moss_golem") m.hp = 24;
                mobs.push_back(m);
                break;
            }
    }
}

bool attack(V3 d) {
    for (size_t i = 0; i < mobs.size(); i++) {
        Mob& m = mobs[i];
        V3 c = {m.pos.x - eye.x, m.pos.y + 0.8f - eye.y, m.pos.z - eye.z};
        float t = c.x * d.x + c.y * d.y + c.z * d.z, ex = c.x - d.x * t, ey = c.y - d.y * t, ez = c.z - d.z * t;
        if (t < 0 || t > 4 || ex * ex + ey * ey + ez * ez > 0.8f) continue;
        m.hp -= held >= 0 && assets[holdable[held]].kind == KIND_WEAPON ? 5 : 2;
        m.angry = 10; m.vy = 4; m.plan = 0;
        if (m.hp <= 0) { if (assets[m.asset].name == "bramble_boar") food = std::min(20, food + 8); mobs.erase(mobs.begin() + i); }
        return true;
    }
    return false;
}

// Zombies hunt, golems fight back, everything else grazes and runs when hit
void updateMobs(float dt) {
    int i = 0;
    for (Mob& m : mobs) {
        i++;
        const Asset& a = assets[m.asset];
        bool zombie = a.name == "zombie", golem = a.name == "moss_golem";
        float dx = eye.x - m.pos.x, dz = eye.z - m.pos.z, d = std::sqrt(dx * dx + dz * dz) + 0.001f;
        m.cool -= dt; m.timer -= dt; m.plan -= dt; m.angry -= dt;
        bool chase = (zombie && d < 14) || (golem && m.angry > 0 && d < 18);
        bool flee = !zombie && !golem && m.angry > 0;
        if (chase || flee) {
            if (m.plan <= 0) {
                m.plan = 0.5f + (i % 5) * 0.07f;
                findPath(m, flee ? m.pos.x - dx / d * 12 : eye.x, flee ? m.pos.z - dz / d * 12 : eye.z);
            }
        } else if (m.timer <= 0) {
            m.timer = 4 + hashf(i, (int)gameTime, 33) * 5;
            m.path.clear();
            if (hashf(i, (int)gameTime, 34) > 0.4f) // otherwise rest
                findPath(m, m.pos.x + hashf(i, (int)gameTime, 35) * 14 - 7, m.pos.z + hashf(i, (int)gameTime, 36) * 14 - 7);
        }
        float wx = 0, wz = 0;
        while (!m.path.empty()) {
            wx = m.path.back().first + 0.5f - m.pos.x; wz = m.path.back().second + 0.5f - m.pos.z;
            if (wx * wx + wz * wz > 0.3f) break;
            m.path.pop_back();
        }
        bool go = !m.path.empty();
        float want = go ? std::atan2(wx, -wz) : m.yaw;
        if (chase && d < 0.9f - a.z0) {
            go = false; want = std::atan2(dx, -dz);
            if (std::fabs(eye.y - 1.6f - m.pos.y) < 1.6f && m.cool <= 0) { hp -= golem ? 5 : 3; m.cool = 1.2f; }
        } else if (!go && d < 5) want = std::atan2(dx, -dz); // look at the player

        float diff = std::remainder(want - m.yaw, 6.2831853f);
        float turn = std::max(-3.5f * dt, std::min(3.5f * dt, diff));
        if (fits(a, m.pos, m.yaw + turn)) m.yaw += turn;
        else { // no room to turn: back off
            V3 b = {m.pos.x - std::sin(m.yaw) * dt, m.pos.y, m.pos.z + std::cos(m.yaw) * dt};
            if (fits(a, b, m.yaw)) m.pos = b;
            m.stuck += dt;
        }
        float v = go ? (flee ? 3.2f : chase ? (zombie ? 2.1f : 1.6f) : 1.f) * std::max(0.f, std::cos(diff)) : 0;
        V3 n = {m.pos.x + std::sin(m.yaw) * v * dt, m.pos.y, m.pos.z - std::cos(m.yaw) * v * dt};
        for (const Mob& o : mobs) {
            if (&o == &m) continue;
            float r = 0.45f * (a.x1 - a.x0 + assets[o.asset].x1 - assets[o.asset].x0);
            float now = std::hypot(o.pos.x - m.pos.x, o.pos.z - m.pos.z), next = std::hypot(o.pos.x - n.x, o.pos.z - n.z);
            if (next < r && next < now) { v = 0; m.stuck += dt; }
        }
        bool moved = false, ground = !fits(a, {m.pos.x, m.pos.y - 0.06f, m.pos.z}, m.yaw);
        if (v > 0.05f) {
            if (fits(a, n, m.yaw)) { m.pos = n; moved = true; m.stuck = std::max(0.f, m.stuck - dt); }
            else if (ground && fits(a, {n.x, n.y + 1.05f, n.z}, m.yaw)) m.vy = 7.5f; // hop up a step
            else m.stuck += dt;
        }
        if (m.stuck > 1) { m.stuck = 0; m.path.clear(); m.plan = 0.6f; m.timer = 0; }
        if (!fits(a, m.pos, m.yaw)) { m.pos.y += 3 * dt; m.vy = 0; } // a block was placed on it
        else {
            m.vy = std::max(-12.f, m.vy - 22 * dt);
            V3 p = {m.pos.x, m.pos.y + m.vy * dt, m.pos.z};
            if (fits(a, p, m.yaw)) m.pos.y = p.y;
            else {
                V3 land = {m.pos.x, std::floor(m.pos.y + 0.001f), m.pos.z};
                if (m.vy < 0 && fits(a, land, m.yaw)) m.pos = land;
                m.vy = 0;
            }
        }
        m.amp += ((moved ? 1.f : 0.f) - m.amp) * std::min(1.f, 8 * dt);
        if (moved) m.walk += v * dt * 4;
    }
}

const char* AVS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec2 aUv; layout(location=2) in vec3 aSwing; layout(location=3) in float aShade;
uniform mat4 uViewProj, uModel; uniform float uSwing, uFrame, uFrames, uTime, uSway;
out vec2 vUv; out float vShade; out vec3 vPos;
void main(){
  vec3 p=aPos;
  float a=uSwing*aSwing.x, s=sin(a), c=cos(a);
  vec2 d=p.yz-aSwing.yz;
  p.yz=aSwing.yz+vec2(c*d.x-s*d.y, s*d.x+c*d.y);
  vec4 w=uModel*vec4(p,1.0);
  if(uSway>0.5) w.x+=0.025*sin(uTime*1.8+w.x+w.z)*fract(aPos.y*0.999);
  vPos=w.xyz; vShade=aShade; vUv=vec2(aUv.x,(aUv.y+uFrame)/uFrames);
  gl_Position=uViewProj*w;
})";

const char* AFS = R"(#version 300 es
precision mediump float;
in vec2 vUv; in float vShade; in highp vec3 vPos;
uniform sampler2D uTex; uniform highp vec3 uEye; uniform float uGlow, uBlend;
out vec4 color;
void main(){
  vec4 t=texture(uTex,vUv);
  if(t.a < (uBlend>0.5 ? 0.02 : 0.5)) discard;
  vec3 c=t.rgb*mix(vec3(vShade)*vec3(1.18,1.10,0.95), vec3(1.25), uGlow);
  c=mix(vec3(dot(c,vec3(0.3,0.6,0.1))),c,1.15);
  float fog=smoothstep(35.0,95.0,distance(vPos,uEye));
  color=vec4(mix(c,vec3(0.70,0.82,0.95),fog), uBlend>0.5 ? t.a : 1.0);
})";

void drawAsset(const Asset& a, const Buffer& b, const float* model, float swing) {
    if (!b.count) return;
    glUniformMatrix4fv(glGetUniformLocation(assetProg, "uModel"), 1, GL_FALSE, model);
    glUniform1f(glGetUniformLocation(assetProg, "uSwing"), swing);
    glUniform1f(glGetUniformLocation(assetProg, "uTime"), gameTime);
    glUniform1f(glGetUniformLocation(assetProg, "uSway"), a.kind == KIND_BLOCK && !(a.flags & (F_SOLID | F_TRANSLUCENT)) && a.name != "torch" ? 1.f : 0.f);
    glUniform1f(glGetUniformLocation(assetProg, "uFrame"), (float)((long long)(gameTime * 1000 / a.frameMs) % a.frames));
    glUniform1f(glGetUniformLocation(assetProg, "uFrames"), (float)a.frames);
    glUniform1f(glGetUniformLocation(assetProg, "uGlow"), (a.flags & F_GLOW) ? 1.f : 0.f);
    glUniform1f(glGetUniformLocation(assetProg, "uBlend"), (a.flags & F_TRANSLUCENT) ? 1.f : 0.f);
    glBindTexture(GL_TEXTURE_2D, a.tex);
    glBindVertexArray(b.vao);
    glDrawArrays(GL_TRIANGLES, 0, b.count);
}

// f, r, u are the camera directions
void drawAssets(const float* viewProj, V3 f, V3 r, V3 u) {
    if (assets.empty()) return;
    if (placedDirty) buildPlaced();
    const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    glUseProgram(assetProg);
    glUniformMatrix4fv(glGetUniformLocation(assetProg, "uViewProj"), 1, GL_FALSE, viewProj);
    glUniform3f(glGetUniformLocation(assetProg, "uEye"), eye.x, eye.y, eye.z);
    glDisable(GL_CULL_FACE); // flat parts such as flowers are visible from both sides

    for (const Asset& a : assets)
        if (a.kind == KIND_BLOCK && !(a.flags & F_TRANSLUCENT)) drawAsset(a, a.world, identity, 0);
    for (const Mob& m : mobs) {
        float s = std::sin(m.yaw), c = std::cos(m.yaw);
        // model front is -Z, turned to face the walking direction
        const float model[16] = {c, 0, s, 0, 0, 1, 0, 0, -s, 0, c, 0, m.pos.x, m.pos.y, m.pos.z, 1};
        drawAsset(assets[m.asset], assets[m.asset].world, model, std::sin(m.walk) * 0.6f * m.amp);
    }

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    for (const Asset& a : assets)
        if (a.kind == KIND_BLOCK && (a.flags & F_TRANSLUCENT)) drawAsset(a, a.world, identity, 0);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);

    if (held >= 0) { // item in the right hand, drawn over the world
        const Asset& a = assets[holdable[held]];
        bool block = a.kind == KIND_BLOCK;
        float chop = swingTime < 0.3f ? std::sin(swingTime / 0.3f * 3.14159f) : 0;
        float scale = block ? 0.22f : 0.36f;
        float tilt = (block ? 0.f : 0.45f) + chop * 0.9f; // lean the blade forward
        float turn = block ? 0.7f : 0.25f;
        auto mix3 = [](V3 a, float x, V3 b, float y, V3 c, float z) {
            return V3{a.x * x + b.x * y + c.x * z, a.y * x + b.y * y + c.y * z, a.z * x + b.z * y + c.z * z};
        };
        V3 side = mix3(r, std::cos(turn), f, std::sin(turn), u, 0);
        V3 back = mix3(r, std::sin(turn), f, -std::cos(turn), u, 0);
        V3 up = mix3(u, std::cos(tilt), back, -std::sin(tilt), r, 0);
        V3 forward = mix3(back, std::cos(tilt), u, std::sin(tilt), r, 0);
        V3 pos = mix3(f, 0.6f, r, 0.34f, u, block ? -0.36f : -0.34f);
        float model[16] = {side.x * scale, side.y * scale, side.z * scale, 0, up.x * scale, up.y * scale, up.z * scale, 0,
            forward.x * scale, forward.y * scale, forward.z * scale, 0, eye.x + pos.x, eye.y + pos.y, eye.z + pos.z, 1};
        // blocks sit in 0..1, so move their centre to the hand
        if (block)
            for (int i = 0; i < 3; i++) model[12 + i] -= (model[i] + model[4 + i] + model[8 + i]) * 0.5f;
        glClear(GL_DEPTH_BUFFER_BIT);
        drawAsset(a, block ? a.hand : a.world, model, 0);
    }
    glBindVertexArray(0);
    glEnable(GL_CULL_FACE);
}
