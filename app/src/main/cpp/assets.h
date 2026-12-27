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
    std::vector<float> quads; // 4 vertices per quad, STRIDE floats each
    GLuint tex = 0;
    Buffer world; // every placed copy of a block, or the mob / weapon model
    Buffer hand;  // one copy of a block, for holding it
};
struct Placed { int x, y, z, asset; };
struct Mob { int asset; V3 pos; float yaw, timer, walk; };

std::vector<Asset> assets;
std::vector<Placed> placed;
std::vector<Mob> mobs;
std::vector<int> holdable; // blocks and weapons the player can take in hand
int held = -1;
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

// Three of every mob, standing on the ground around the start point
void spawnMobs() {
    mobs.clear();
    int n = 0;
    for (int id = 0; id < (int)assets.size(); id++) {
        if (assets[id].kind != KIND_MOB) continue;
        for (int i = 0; i < 3 && mobs.size() < 24; i++, n++) {
            float angle = n * 2.4f, dist = 5 + n % 7;
            float x = 64.5f + std::sin(angle) * dist, z = 64.5f - std::cos(angle) * dist;
            mobs.push_back({id, {x, (float)surface((int)x, (int)z), z}, angle, 0, 0});
        }
    }
}

void updateMobs(float dt) {
    int i = 0;
    for (Mob& m : mobs) {
        m.timer -= dt;
        if (m.timer <= 0) {
            m.timer = 2 + hashf(i, (int)gameTime, 31) * 4;
            m.yaw = hashf(i, (int)gameTime, 32) * 6.283f;
        }
        float x = m.pos.x + std::sin(m.yaw) * dt, z = m.pos.z - std::cos(m.yaw) * dt;
        int y = (int)std::floor(m.pos.y + 0.01f);
        bool blocked = x < 1 || z < 1 || x > W - 1 || z > W - 1
            || (solid((int)x, y, (int)z) && solid((int)x, y + 1, (int)z)); // steps up one block at most
        if (blocked) m.yaw += 3.14f;
        else {
            m.pos.x = x; m.pos.z = z; m.walk += dt * 6;
            float ground = y + 1;
            while (ground > 0 && !solid((int)x, (int)ground - 1, (int)z)) ground--;
            m.pos.y += std::max(-6 * dt, std::min(6 * dt, ground - m.pos.y));
        }
        i++;
    }
}

const char* AVS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec2 aUv; layout(location=2) in vec3 aSwing; layout(location=3) in float aShade;
uniform mat4 uViewProj, uModel; uniform float uSwing, uFrame, uFrames;
out vec2 vUv; out float vShade; out vec3 vPos;
void main(){
  vec3 p=aPos;
  float a=uSwing*aSwing.x, s=sin(a), c=cos(a);
  vec2 d=p.yz-aSwing.yz;
  p.yz=aSwing.yz+vec2(c*d.x-s*d.y, s*d.x+c*d.y);
  vec4 w=uModel*vec4(p,1.0);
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
  vec3 c=t.rgb*mix(vShade*1.05, 1.15, uGlow);
  float fog=smoothstep(35.0,95.0,distance(vPos,uEye));
  color=vec4(mix(c,vec3(0.70,0.82,0.95),fog), uBlend>0.5 ? t.a : 1.0);
})";

void drawAsset(const Asset& a, const Buffer& b, const float* model, float swing) {
    if (!b.count) return;
    glUniformMatrix4fv(glGetUniformLocation(assetProg, "uModel"), 1, GL_FALSE, model);
    glUniform1f(glGetUniformLocation(assetProg, "uSwing"), swing);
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
        drawAsset(assets[m.asset], assets[m.asset].world, model, std::sin(m.walk) * 0.6f);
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
