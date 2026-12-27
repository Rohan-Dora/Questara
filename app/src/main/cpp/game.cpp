#include <jni.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
constexpr int W = 128, H = 32, CS = 16, CN = W / CS;
// Values from CUSTOM upwards are blocks exported from Blockbench
enum Block : uint8_t { AIR, GRASS, DIRT, BEDROCK, WOOD, LEAVES, CUSTOM = 16 };
struct V3 { float x, y, z; };
const V3 SUN = {0.45f, 0.80f, 0.40f};
uint8_t world[W][H][W];
bool fresh = true, onGround = false;
int seed = 1;
float hungerT = 0, regenT = 0;
std::string savePath;
V3 eye = {64.5f, 24.f, 64.5f};
float yaw = 0.7f, pitch = -0.3f, velY = 0, aspect = 1.6f;
int screenW = 1, screenH = 1;
GLuint prog, skyProg, tex;
struct Chunk { GLuint vao = 0, vbo = 0; int count = 0; } chunks[CN][CN];
std::chrono::steady_clock::time_point last;

float hashf(int x, int y, int s) {
    uint32_t h = x * 374761393u + y * 668265263u + s * 1442695041u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xffff) / 65535.f;
}
// Value noise; wraps every `period` cells, so textures tile seamlessly
float noise(float x, float y, int period, int s) {
    int ix = (int)std::floor(x), iy = (int)std::floor(y);
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
    auto h = [&](int a, int b) { return hashf(((a % period) + period) % period, ((b % period) + period) % period, s); };
    float a = h(ix, iy) + (h(ix + 1, iy) - h(ix, iy)) * fx;
    float b = h(ix, iy + 1) + (h(ix + 1, iy + 1) - h(ix, iy + 1)) * fx;
    return a + (b - a) * fy;
}
bool inside(int x, int y, int z) { return x >= 0 && y >= 0 && z >= 0 && x < W && y < H && z < W; }
bool solid(int x, int y, int z);   // blocks movement
bool opaque(int x, int y, int z);  // fills its cell, hides neighbouring faces

#include "assets.h"

bool solid(int x, int y, int z) {
    if (!inside(x, y, z) || world[x][y][z] == AIR) return false;
    int a = assetAt(x, y, z);
    return a < 0 || (assets[a].flags & F_SOLID);
}
bool opaque(int x, int y, int z) {
    if (!inside(x, y, z) || world[x][y][z] == AIR) return false;
    int a = assetAt(x, y, z);
    return a < 0 || (assets[a].flags & (F_FULL | F_TRANSLUCENT)) == F_FULL;
}

void generate() {
    for (int x = 0; x < W; x++)
        for (int z = 0; z < W; z++) {
            float n = noise(x / 24.f, z / 24.f, 1000, seed) * 9 + noise(x / 9.f, z / 9.f, 1000, seed + 1) * 3;
            int h = 3 + (int)n;
            for (int y = 0; y <= h; y++) world[x][y][z] = y == 0 ? BEDROCK : (y == h ? GRASS : DIRT);
        }
    for (int x = 4; x < W - 4; x += 7)
        for (int z = 4; z < W - 4; z += 7) {
            if (hashf(x, z, 9) > 0.22f) continue;
            int y = H - 1;
            while (y > 0 && !world[x][y][z]) y--;
            int top = y + 4;
            for (int dx = -2; dx <= 2; dx++)
                for (int dz = -2; dz <= 2; dz++)
                    for (int dy = -1; dy <= 2; dy++)
                        if (dx * dx + dz * dz + dy * dy * 2 <= 6) world[x + dx][top + dy][z + dz] = LEAVES;
            for (int i = y + 1; i <= top; i++) world[x][i][z] = WOOD;
        }
    int y = H - 1;
    while (y > 0 && !world[64][y][64]) y--;
    eye.y = y + 2.7f;
}

void makeTextures() {
    static uint8_t px[6][32][32][4];
    for (int t = 0; t < 6; t++)
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 32; x++) {
                float soft = noise(x / 8.f, y / 8.f, 4, t), fine = noise(x / 2.f, y / 2.f, 16, t + 20), grain = hashf(x, y, t + 40);
                float k = 0.72f + soft * 0.3f + fine * 0.2f + grain * 0.08f;
                int r = 134, g = 93, b = 61; // dirt
                if (t == 0 || (t == 1 && y < 6 + (int)(noise(x / 2.f, 0, 16, 7) * 7))) { r = 92; g = 158; b = 56; }
                else if (t == 3) { r = g = b = 85; k = 0.35f + noise(x / 4.f, y / 4.f, 8, 3) * 1.1f + grain * 0.2f; }
                else if (t == 4) { r = 112; g = 80; b = 48; k = 0.65f + noise(x / 2.f, y / 16.f, 16, 4) * 0.6f + grain * 0.1f; }
                else if (t == 5) { r = 56; g = 122; b = 46; k = 0.5f + fine * 0.8f + grain * 0.2f; }
                if ((t == 1 || t == 2) && hashf(x / 2, y / 2, 11) > 0.93f) k *= 1.22f; // pebbles
                int c[3] = {r, g, b};
                for (int i = 0; i < 3; i++) px[t][y][x][i] = (uint8_t)std::min(255.f, c[i] * k);
                px[t][y][x][3] = 255;
            }
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D_ARRAY, tex);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 32, 32, 6, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

float sunlight(V3 p) {
    for (int i = 0; i < 48; i++) {
        p.x += SUN.x * 0.4f; p.y += SUN.y * 0.4f; p.z += SUN.z * 0.4f;
        if (p.y >= H) break;
        if (opaque((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z))) return 0;
    }
    return 1;
}

// Builds visible faces only, with baked ambient occlusion and sun shadows
void mesh(int cx, int cz) {
    std::vector<float> out;
    for (int x = cx * CS; x < (cx + 1) * CS; x++)
    for (int y = 0; y < H; y++)
    for (int z = cz * CS; z < (cz + 1) * CS; z++) {
        int type = world[x][y][z];
        if (!type || type >= CUSTOM) continue;
        for (int f = 0; f < 6; f++) {
            int a = f / 2, u = (a + 1) % 3, v = (a + 2) % 3, s = f % 2 ? 1 : -1;
            int base[3] = {x, y, z}, n[3] = {x, y, z};
            n[a] += s;
            if (n[1] < 0 || opaque(n[0], n[1], n[2])) continue;
            int layer = type == GRASS ? (f == 3 ? 0 : (f == 2 ? 2 : 1)) : type;
            float facing = std::max(0.f, s * (a == 0 ? SUN.x : a == 1 ? SUN.y : SUN.z));
            float vert[4][8];
            int ao[4];
            for (int i = 0; i < 4; i++) {
                int cu = (i == 1 || i == 2), cv = i >= 2;
                int du = cu ? 1 : -1, dv = cv ? 1 : -1;
                int p1[3] = {n[0], n[1], n[2]}, p2[3] = {n[0], n[1], n[2]}, p3[3] = {n[0], n[1], n[2]};
                p1[u] += du; p2[v] += dv; p3[u] += du; p3[v] += dv;
                int s1 = opaque(p1[0], p1[1], p1[2]), s2 = opaque(p2[0], p2[1], p2[2]), c = opaque(p3[0], p3[1], p3[2]);
                ao[i] = (s1 && s2) ? 0 : 3 - s1 - s2 - c;
                float l[3], q[3];
                l[a] = s > 0; l[u] = cu; l[v] = cv;
                for (int k = 0; k < 3; k++) q[k] = base[k] + l[k];
                q[a] += s * 0.05f; q[u] -= du * 0.2f; q[v] -= dv * 0.2f;
                float sh = facing > 0 ? (sunlight({q[0], q[1], q[2]}) + sunlight({q[0] + .35f, q[1], q[2]}) + sunlight({q[0], q[1], q[2] + .35f})) / 3 : 0;
                float data[8] = {base[0] + l[0], base[1] + l[1], base[2] + l[2],
                    a == 0 ? l[2] : l[0], a == 1 ? l[2] : 1 - l[1], (float)layer,
                    sh * facing, 0.35f + ao[i] * 0.217f};
                std::copy(data, data + 8, vert[i]);
            }
            const int A[6] = {0, 1, 2, 0, 2, 3}, B[6] = {1, 2, 3, 1, 3, 0};
            const int* order = ao[0] + ao[2] >= ao[1] + ao[3] ? A : B;
            for (int i = 0; i < 6; i++) {
                int j = order[s > 0 ? i : 5 - i];
                out.insert(out.end(), vert[j], vert[j] + 8);
            }
        }
    }
    Chunk& ch = chunks[cx][cz];
    if (!ch.vao) { glGenVertexArrays(1, &ch.vao); glGenBuffers(1, &ch.vbo); }
    glBindVertexArray(ch.vao);
    glBindBuffer(GL_ARRAY_BUFFER, ch.vbo);
    glBufferData(GL_ARRAY_BUFFER, out.size() * sizeof(float), out.data(), GL_STATIC_DRAW);
    const int size[3] = {3, 3, 2}, off[3] = {0, 3, 6};
    for (int i = 0; i < 3; i++) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, size[i], GL_FLOAT, GL_FALSE, 32, (void*)(off[i] * sizeof(float)));
    }
    ch.count = (int)out.size() / 8;
    glBindVertexArray(0);
}

GLuint program(const char* vs, const char* fs) {
    GLuint p = glCreateProgram();
    const char* src[2] = {vs, fs};
    for (int i = 0; i < 2; i++) {
        GLuint s = glCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        glShaderSource(s, 1, &src[i], nullptr);
        glCompileShader(s);
        char log[512] = "";
        glGetShaderInfoLog(s, 512, nullptr, log);
        if (log[0]) __android_log_print(ANDROID_LOG_WARN, "Questara", "%s", log);
        glAttachShader(p, s);
    }
    glLinkProgram(p);
    return p;
}

const char* VS = R"(#version 300 es
layout(location=0) in vec3 aPos; layout(location=1) in vec3 aTex; layout(location=2) in vec2 aLight;
uniform mat4 uMvp; uniform float uTime;
out vec3 vPos; out vec3 vTex; out vec2 vLight;
void main(){ vPos=aPos; vTex=aTex; vLight=aLight; vec3 q=aPos;
  if(aTex.z==5.0) q.xz+=0.05*sin(uTime*1.7+aPos.x+aPos.y+aPos.z);
  gl_Position=uMvp*vec4(q,1.0); })";

const char* FS = R"(#version 300 es
precision mediump float; precision mediump sampler2DArray;
in highp vec3 vPos; in vec3 vTex; in vec2 vLight;
uniform sampler2DArray uTex; uniform highp vec3 uEye;
out vec4 color;
void main(){
  vec3 base=texture(uTex,vTex).rgb;
  base*=0.94+0.1*sin(vPos.x*0.21)*sin(vPos.z*0.17);
  vec3 light=vec3(0.60,0.70,0.90)*(0.45+0.55*vLight.y)+vec3(0.78,0.62,0.34)*vLight.x;
  vec3 c=base*light;
  c=c/(1.0+c*0.12)*1.1;
  c=mix(vec3(dot(c,vec3(0.3,0.6,0.1))),c,1.18);
  float fog=smoothstep(35.0,95.0,distance(vPos,uEye));
  color=vec4(mix(c,vec3(0.70,0.82,0.95),fog),1.0);
})";

const char* SKY_VS = R"(#version 300 es
uniform vec3 uF, uR, uU;
out vec3 vDir;
void main(){
  vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2)*2.0-1.0;
  vDir=uF+uR*p.x+uU*p.y;
  gl_Position=vec4(p,0.0,1.0);
})";

const char* SKY_FS = R"(#version 300 es
precision highp float;
in vec3 vDir; out vec4 color;
uniform float uTime; uniform vec3 uEye;
float h(vec2 p){ return fract(sin(dot(p,vec2(12.9898,78.233)))*43758.5453); }
float vn(vec2 p){ vec2 i=floor(p), f=fract(p); f=f*f*(3.0-2.0*f);
  return mix(mix(h(i),h(i+vec2(1,0)),f.x), mix(h(i+vec2(0,1)),h(i+vec2(1,1)),f.x), f.y); }
void main(){
  vec3 d=normalize(vDir);
  vec3 c=mix(vec3(0.70,0.82,0.95),vec3(0.25,0.48,0.85),clamp(d.y*1.8,0.0,1.0));
  float s=max(dot(d,normalize(vec3(0.45,0.80,0.40))),0.0);
  c+=vec3(1.0,0.85,0.55)*(pow(s,800.0)+pow(s,12.0)*0.2);
  if(d.y>0.02){
    vec2 q=d.xz/d.y*1.5+uEye.xz*0.01+vec2(uTime*0.015,0.0);
    float n=0.0, a=0.5;
    for(int i=0;i<4;i++){ n+=a*vn(q); q*=2.1; a*=0.5; }
    c=mix(c,vec3(1.0,0.98,0.95),smoothstep(0.45,0.72,n)*smoothstep(0.02,0.25,d.y));
  }
  color=vec4(c,1.0);
})";

bool collides(V3 p) { // p = eye; body is 0.6 wide, 1.8 tall
    if (p.x < 0.3f || p.z < 0.3f || p.x > W - 0.3f || p.z > W - 0.3f) return true;
    for (int x = (int)(p.x - 0.3f); x <= (int)(p.x + 0.3f); x++)
        for (int y = (int)std::floor(p.y - 1.6f); y <= (int)std::floor(p.y + 0.2f); y++)
            for (int z = (int)(p.z - 0.3f); z <= (int)(p.z + 0.3f); z++)
                if (solid(x, y, z)) return true;
    return false;
}

// Rebuilds everything a changed cell can affect
void changed(int x, int z) {
    for (int cx = x / CS - 1; cx <= x / CS + 1; cx++)
        for (int cz = z / CS - 1; cz <= z / CS + 1; cz++)
            if (cx >= 0 && cz >= 0 && cx < CN && cz < CN) mesh(cx, cz);
    placedDirty = true;
}

void breakBlock(V3 d) {
    if (attack(d)) return;
    for (float t = 0; t < 6; t += 0.02f) {
        int x = (int)std::floor(eye.x + d.x * t), y = (int)std::floor(eye.y + d.y * t), z = (int)std::floor(eye.z + d.z * t);
        if (!inside(x, y, z) || world[x][y][z] == AIR) continue;
        if (world[x][y][z] == BEDROCK) return;
        int v = world[x][y][z], a = v >= CUSTOM ? v - CUSTOM : find(v == WOOD ? "log" : v == LEAVES ? "leaves" : "dirt");
        if (a >= 0) inv[a]++;
        world[x][y][z] = AIR;
        placed.erase(std::remove_if(placed.begin(), placed.end(),
            [&](const Placed& p) { return p.x == x && p.y == y && p.z == z; }), placed.end());
        changed(x, z);
        return;
    }
}

// Puts the held block into the last empty cell in front of the first filled one
void placeBlock(V3 d) {
    if (held < 0 || assets[holdable[held]].kind != KIND_BLOCK) return;
    int id = holdable[held], px = -1, py = 0, pz = 0;
    if (inv[id] <= 0) return;
    if (assets[id].name == "berry_bush" && food < 20) { inv[id]--; food = std::min(20, food + 4); return; }
    for (float t = 0; t < 6; t += 0.02f) {
        int x = (int)std::floor(eye.x + d.x * t), y = (int)std::floor(eye.y + d.y * t), z = (int)std::floor(eye.z + d.z * t);
        if (!inside(x, y, z)) continue;
        if (world[x][y][z] == AIR) { px = x; py = y; pz = z; continue; }
        if (px < 0) return;
        world[px][py][pz] = (uint8_t)(CUSTOM + id);
        if (collides(eye)) { world[px][py][pz] = AIR; return; } // never inside the player
        placed.push_back({px, py, pz, id});
        inv[id]--;
        changed(px, pz);
        return;
    }
}

V3 lookDir() {
    float cp = std::cos(pitch);
    return {cp * std::sin(yaw), std::sin(pitch), -cp * std::cos(yaw)};
}
} // namespace

extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_init(JNIEnv*, jobject) {
    prog = program(VS, FS);
    skyProg = program(SKY_VS, SKY_FS);
    assetProg = program(AVS, AFS);
    assets.clear(); // the activity loads them again for the new GL context
    holdable.clear();
    makeTextures();
    last = std::chrono::steady_clock::now();
}

extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_resize(JNIEnv*, jobject, jint w, jint h) {
    screenW = w; screenH = h; aspect = (float)w / h;
    glViewport(0, 0, w, h);
}

extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_frame(
        JNIEnv*, jobject, jfloat mx, jfloat my, jfloat lx, jfloat ly, jboolean jump, jboolean hit) {
    auto now = std::chrono::steady_clock::now();
    float dt = std::min(0.05f, std::chrono::duration<float>(now - last).count());
    last = now;

    yaw += lx * 0.005f;
    pitch = std::max(-1.5f, std::min(1.5f, pitch - ly * 0.005f));
    float sy = std::sin(yaw), cy = std::cos(yaw), sp = std::sin(pitch), cp = std::cos(pitch);
    V3 f = {cp * sy, sp, -cp * cy}, r = {cy, 0, sy}, u = {-sy * sp, cp, cy * sp};

    V3 p = eye;
    p.x += (r.x * mx - sy * my) * 4.5f * dt;
    if (!collides(p)) eye.x = p.x;
    p = eye;
    p.z += (r.z * mx + cy * my) * 4.5f * dt;
    if (!collides(p)) eye.z = p.z;
    if (jump && onGround) velY = 7.5f;
    velY -= 22.f * dt;
    p = eye;
    p.y += velY * dt;
    onGround = false;
    if (!collides(p)) eye.y = p.y;
    else { if (velY < -12) hp -= (int)(-velY - 11); onGround = velY < 0; velY = 0; }
    gameTime += dt;
    swingTime += dt;
    if (hit) { swingTime = 0; breakBlock(f); }
    updateMobs(dt);
    if ((hungerT += dt) > 12) { hungerT = 0; if (food > 0) food--; else hp--; }
    if ((regenT += dt) > 4) { regenT = 0; if (food > 6 && hp < 20) hp++; }
    if (hp <= 0) { eye = {64.5f, surface(64, 64) + 1.7f, 64.5f}; hp = food = 20; velY = 0; memset(inv, 0, sizeof inv); }

    const float fy = 1.428f, fx = fy / aspect, zn = 0.1f, zf = 200.f;
    const float A = (zf + zn) / (zf - zn), B = -2 * zf * zn / (zf - zn);
    auto dot = [](V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    float m[16] = {
        fx * r.x, fy * u.x, A * f.x, f.x,
        fx * r.y, fy * u.y, A * f.y, f.y,
        fx * r.z, fy * u.z, A * f.z, f.z,
        -fx * dot(r, eye), -fy * dot(u, eye), -A * dot(f, eye) + B, -dot(f, eye)};

    glClear(GL_DEPTH_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glBindVertexArray(0);
    glUseProgram(skyProg);
    glUniform3f(glGetUniformLocation(skyProg, "uF"), f.x, f.y, f.z);
    glUniform3f(glGetUniformLocation(skyProg, "uR"), r.x / fx, 0, r.z / fx);
    glUniform3f(glGetUniformLocation(skyProg, "uU"), u.x / fy, u.y / fy, u.z / fy);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glUseProgram(prog);
    glUniformMatrix4fv(glGetUniformLocation(prog, "uMvp"), 1, GL_FALSE, m);
    glUniform3f(glGetUniformLocation(prog, "uEye"), eye.x, eye.y, eye.z);
    glBindTexture(GL_TEXTURE_2D_ARRAY, tex);
    for (int x = 0; x < CN; x++)
        for (int z = 0; z < CN; z++) {
            V3 c = {(x + 0.5f) * CS - eye.x, H * 0.25f - eye.y, (z + 0.5f) * CS - eye.z};
            if (dot(f, c) < -20 || c.x * c.x + c.z * c.z > 110 * 110) continue; // behind or lost in fog
            glBindVertexArray(chunks[x][z].vao);
            glDrawArrays(GL_TRIANGLES, 0, chunks[x][z].count);
        }

    drawAssets(m, f, r, u);

    // Crosshair
    glEnable(GL_SCISSOR_TEST);
    glClearColor(1, 1, 1, 1);
    int hx = screenW / 2, hy = screenH / 2;
    glScissor(hx - 16, hy - 2, 32, 4); glClear(GL_COLOR_BUFFER_BIT);
    glScissor(hx - 2, hy - 16, 4, 32); glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
}

extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_addAsset(JNIEnv* env, jobject, jstring name, jbyteArray data) {
    const char* n = env->GetStringUTFChars(name, nullptr);
    jbyte* bytes = env->GetByteArrayElements(data, nullptr);
    if (!loadAsset(n, (const uint8_t*)bytes, (size_t)env->GetArrayLength(data)))
        __android_log_print(ANDROID_LOG_WARN, "Questara", "Bad asset file: %s", n);
    env->ReleaseByteArrayElements(data, bytes, JNI_ABORT);
    env->ReleaseStringUTFChars(name, n);
}

// Call once after all assets are added
extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_assetsReady(JNIEnv*, jobject) {
    if (held >= (int)holdable.size()) held = holdable.empty() ? -1 : 0;
    if (fresh) {
        const char* plants[] = {"tall_grass", "tall_grass", "tall_grass", "flower", "sunbell", "berry_bush"};
        for (int i = 0; i < 900; i++) {
            int x = 1 + (int)(hashf(i, 7, seed) * 125), z = 1 + (int)(hashf(i, 8, seed) * 125), a = find(plants[i % 6]), y = surface(x, z);
            if (a >= 0 && y < H && world[x][y - 1][z] == GRASS && world[x][y][z] == AIR) world[x][y][z] = CUSTOM + a;
        }
        fresh = false;
    }
    placed.clear();
    for (int x = 0; x < W; x++) for (int y = 0; y < H; y++) for (int z = 0; z < W; z++) {
        if (world[x][y][z] < CUSTOM) continue;
        if (world[x][y][z] - CUSTOM < (int)assets.size()) placed.push_back({x, y, z, world[x][y][z] - CUSTOM});
        else world[x][y][z] = AIR;
    }
    for (int x = 0; x < CN; x++) for (int z = 0; z < CN; z++) { chunks[x][z] = Chunk(); mesh(x, z); }
    if (mobs.empty()) spawnMobs();
    placedDirty = true;
}

// Takes the next block or weapon in hand and returns its name
extern "C" JNIEXPORT jstring JNICALL Java_com_rohan_questara_Native_nextItem(JNIEnv* env, jobject) {
    if (holdable.empty()) return env->NewStringUTF("ITEM");
    int left = holdable.size();
    do held = (held + 1) % (int)holdable.size();
    while (--left && assets[holdable[held]].kind == KIND_BLOCK && !inv[holdable[held]]);
    return env->NewStringUTF(assets[holdable[held]].name.c_str());
}

extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_place(JNIEnv*, jobject) {
    swingTime = 0;
    placeBlock(lookDir());
}

extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_save(JNIEnv*, jobject) {
    if (fresh) return;
    FILE* f = fopen(savePath.c_str(), "wb");
    if (!f) return;
    fwrite(world, 1, sizeof world, f); fwrite(inv, 1, sizeof inv, f);
    fwrite(&hp, sizeof hp, 1, f); fwrite(&food, sizeof food, 1, f); fwrite(&eye, sizeof eye, 1, f);
    fclose(f);
}
extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_open(JNIEnv* env, jobject, jstring path, jint s) {
    const char* c = env->GetStringUTFChars(path, nullptr); savePath = c; env->ReleaseStringUTFChars(path, c);
    seed = s; hp = food = 20; velY = 0; held = -1; eye = {64.5f, 24.f, 64.5f};
    mobs.clear(); placed.clear(); memset(world, 0, sizeof world); memset(inv, 0, sizeof inv);
    FILE* f = fopen(savePath.c_str(), "rb");
    fresh = !(f && fread(world, 1, sizeof world, f) == sizeof world && fread(inv, 1, sizeof inv, f) == sizeof inv
        && fread(&hp, sizeof hp, 1, f) == 1 && fread(&food, sizeof food, 1, f) == 1 && fread(&eye, sizeof eye, 1, f) == 1);
    if (f) fclose(f);
    if (fresh) { memset(world, 0, sizeof world); memset(inv, 0, sizeof inv); hp = food = 20; eye = {64.5f, 24.f, 64.5f}; generate(); }
}
extern "C" JNIEXPORT jint JNICALL Java_com_rohan_questara_Native_stat(JNIEnv*, jobject, jint i) {
    return i == 0 ? hp : i == 1 ? food : held < 0 || assets[holdable[held]].kind != KIND_BLOCK ? -1 : inv[holdable[held]];
}
extern "C" JNIEXPORT jstring JNICALL Java_com_rohan_questara_Native_item(JNIEnv* env, jobject) {
    return env->NewStringUTF(held < 0 ? "" : assets[holdable[held]].name.c_str());
}
