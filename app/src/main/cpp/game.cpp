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
enum Block : uint8_t { AIR, GRASS, DIRT, BEDROCK, WOOD, LEAVES };
struct V3 { float x, y, z; };
const V3 SUN = {0.45f, 0.80f, 0.40f};
uint8_t world[W][H][W];
bool onGround = false;
int inv[6], sel = DIRT, hp = 20, seed = 1;
float clockT = 0, regen = 0;
std::string savePath;
struct Mob { V3 p; float yaw, vy, walk, cool; int hp, kind; };
std::vector<Mob> mobs;
V3 eye = {64.5f, 24.f, 64.5f};
float yaw = 0.7f, pitch = -0.3f, velY = 0, aspect = 1.6f;
int screenW = 1, screenH = 1;
GLuint prog, skyProg, tex;
struct Chunk { GLuint vao = 0, vbo = 0; int count = 0; } chunks[CN][CN], mobMesh;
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
bool solid(int x, int y, int z) { return inside(x, y, z) && world[x][y][z] != AIR; }

void generate() {
    for (int x = 0; x < W; x++)
        for (int z = 0; z < W; z++) {
            float n = noise(x / 24.f, z / 24.f, 1000, seed) * 9 + noise(x / 9.f, z / 9.f, 1000, seed + 1) * 3;
            int h = 3 + (int)n;
            for (int y = 0; y <= h; y++) world[x][y][z] = y == 0 ? BEDROCK : (y == h ? GRASS : DIRT);
        }
    for (int x = 4; x < W - 4; x += 7)
        for (int z = 4; z < W - 4; z += 7) {
            if (hashf(x, z, seed + 9) > 0.22f) continue;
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
    static uint8_t px[9][32][32][4];
    for (int t = 0; t < 9; t++)
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 32; x++) {
                float soft = noise(x / 8.f, y / 8.f, 4, t), fine = noise(x / 2.f, y / 2.f, 16, t + 20), grain = hashf(x, y, t + 40);
                float k = 0.72f + soft * 0.3f + fine * 0.2f + grain * 0.08f;
                int r = 134, g = 93, b = 61; // dirt
                if (t == 0 || (t == 1 && y < 6 + (int)(noise(x / 2.f, 0, 16, 7) * 7))) { r = 92; g = 158; b = 56; }
                else if (t == 3) { r = g = b = 85; k = 0.35f + noise(x / 4.f, y / 4.f, 8, 3) * 1.1f + grain * 0.2f; }
                else if (t == 4) { r = 112; g = 80; b = 48; k = 0.65f + noise(x / 2.f, y / 16.f, 16, 4) * 0.6f + grain * 0.1f; }
                else if (t == 5) { r = 56; g = 122; b = 46; k = 0.5f + fine * 0.8f + grain * 0.2f; }
                else if (t >= 6) {
                    const int col[3][3] = {{232, 150, 155}, {88, 140, 72}, {50, 100, 150}};
                    r = col[t - 6][0]; g = col[t - 6][1]; b = col[t - 6][2]; k = 0.85f + fine * 0.25f;
                }
                if ((t == 1 || t == 2) && hashf(x / 2, y / 2, 11) > 0.93f) k *= 1.22f; // pebbles
                int c[3] = {r, g, b};
                for (int i = 0; i < 3; i++) px[t][y][x][i] = (uint8_t)std::min(255.f, c[i] * k);
                px[t][y][x][3] = 255;
            }
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D_ARRAY, tex);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 32, 32, 9, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glGenerateMipmap(GL_TEXTURE_2D_ARRAY);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

float sunlight(V3 p) {
    for (int i = 0; i < 48; i++) {
        p.x += SUN.x * 0.4f; p.y += SUN.y * 0.4f; p.z += SUN.z * 0.4f;
        if (p.y >= H) break;
        if (solid((int)std::floor(p.x), (int)std::floor(p.y), (int)std::floor(p.z))) return 0;
    }
    return 1;
}

void upload(Chunk& ch, const std::vector<float>& out) {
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

// Builds visible faces only, with baked ambient occlusion and sun shadows
void mesh(int cx, int cz) {
    std::vector<float> out;
    for (int x = cx * CS; x < (cx + 1) * CS; x++)
    for (int y = 0; y < H; y++)
    for (int z = cz * CS; z < (cz + 1) * CS; z++) {
        int type = world[x][y][z];
        if (!type) continue;
        for (int f = 0; f < 6; f++) {
            int a = f / 2, u = (a + 1) % 3, v = (a + 2) % 3, s = f % 2 ? 1 : -1;
            int base[3] = {x, y, z}, n[3] = {x, y, z};
            n[a] += s;
            if (n[1] < 0 || solid(n[0], n[1], n[2])) continue;
            int layer = type == GRASS ? (f == 3 ? 0 : (f == 2 ? 2 : 1)) : type;
            float facing = std::max(0.f, s * (a == 0 ? SUN.x : a == 1 ? SUN.y : SUN.z));
            float vert[4][8];
            int ao[4];
            for (int i = 0; i < 4; i++) {
                int cu = (i == 1 || i == 2), cv = i >= 2;
                int du = cu ? 1 : -1, dv = cv ? 1 : -1;
                int p1[3] = {n[0], n[1], n[2]}, p2[3] = {n[0], n[1], n[2]}, p3[3] = {n[0], n[1], n[2]};
                p1[u] += du; p2[v] += dv; p3[u] += du; p3[v] += dv;
                int s1 = solid(p1[0], p1[1], p1[2]), s2 = solid(p2[0], p2[1], p2[2]), c = solid(p3[0], p3[1], p3[2]);
                ao[i] = (s1 && s2) ? 0 : 3 - s1 - s2 - c;
                float l[3], q[3];
                l[a] = s > 0; l[u] = cu; l[v] = cv;
                for (int k = 0; k < 3; k++) q[k] = base[k] + l[k];
                q[a] += s * 0.05f; q[u] -= du * 0.2f; q[v] -= dv * 0.2f;
                float sh = facing > 0 ? sunlight({q[0], q[1], q[2]}) : 0;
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
    upload(chunks[cx][cz], out);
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
  vec3 light=vec3(0.50,0.62,0.82)*vLight.y*0.85+vec3(1.15,0.98,0.72)*vLight.x*(0.6+0.4*vLight.y);
  vec3 c=base*light;
  c*=1.15;
  c=c*(2.51*c+0.03)/(c*(2.43*c+0.59)+0.14);
  c=mix(vec3(dot(c,vec3(0.3,0.6,0.1))),c,1.12);
  float fog=smoothstep(35.0,95.0,distance(vPos,uEye));
  color=vec4(mix(c,mix(vec3(0.70,0.82,0.95),vec3(1.0,0.86,0.66),
      pow(max(dot(normalize(vPos-uEye),vec3(0.45,0.80,0.40)),0.0),4.0)),fog),1.0);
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

int surface(int x, int z) { int y = H - 1; while (y > 0 && !world[x][y][z]) y--; return y; }
V3 spawn() { return {64.5f, surface(64, 64) + 2.7f, 64.5f}; }
void spawnMobs() {
    mobs.clear();
    for (int i = 0; i < 10; i++) {
        int x = 34 + (int)(hashf(i, 1, seed) * 60), z = 34 + (int)(hashf(i, 2, seed) * 60);
        mobs.push_back({{x + .5f, surface(x, z) + 2.7f, z + .5f}, i * 1.3f, 0, 0, 0, 10, i % 2}); // 0 pig, 1 zombie
    }
}

void updateMobs(float dt) {
    int i = 0;
    for (Mob& m : mobs) {
        i++;
        float dx = eye.x - m.p.x, dz = eye.z - m.p.z, dist = std::sqrt(dx * dx + dz * dz);
        bool chase = m.kind == 1 && dist < 14;
        if (chase) m.yaw = std::atan2(dx, -dz);
        else m.yaw += std::sin(clockT * 0.7f + i) * dt;
        float speed = chase ? (dist > 1.1f ? 2.2f : 0) : (std::sin(clockT * 0.5f + i) > 0 ? 1.f : 0);
        m.vy -= 22 * dt;
        V3 p = m.p; p.y += m.vy * dt;
        bool ground = false;
        if (!collides(p)) m.p = p;
        else { ground = m.vy < 0; m.vy = 0; }
        p = m.p;
        p.x += std::sin(m.yaw) * speed * dt; p.z -= std::cos(m.yaw) * speed * dt;
        if (!collides(p)) { m.p = p; m.walk += speed * dt * 4; }
        else if (ground) m.vy = 7;
        m.cool -= dt;
        if (chase && dist < 1.4f && std::fabs(eye.y - m.p.y) < 1.6f && m.cool <= 0) { hp -= 3; m.cool = 1; }
    }
}

// Box part of a mob: local x = right, y = up from feet, z = forward
void box(std::vector<float>& out, const Mob& m, V3 c, V3 half, float swing, float pivot, int layer) {
    float sy = std::sin(m.yaw), cy = std::cos(m.yaw), sw = std::sin(swing), cw = std::cos(swing);
    for (int f = 0; f < 6; f++) {
        int a = f / 2, u = (a + 1) % 3, v = (a + 2) % 3, s = f % 2 ? 1 : -1;
        V3 n = a == 0 ? V3{s * cy, 0, s * sy} : a == 1 ? V3{0, (float)s, 0} : V3{s * sy, 0, -s * cy};
        float sun = std::max(0.f, n.x * SUN.x + n.y * SUN.y + n.z * SUN.z);
        for (int i = 0; i < 6; i++) {
            const int order[6] = {0, 1, 2, 0, 2, 3};
            int j = order[s > 0 ? 5 - i : i], cu = (j == 1 || j == 2), cv = j >= 2;
            float l[3] = {c.x, c.y, c.z}, h[3] = {half.x, half.y, half.z};
            l[a] += s * h[a]; l[u] += (cu ? 1 : -1) * h[u]; l[v] += (cv ? 1 : -1) * h[v];
            float dy = l[1] - pivot, dz = l[2] - c.z;
            float y = pivot + dy * cw - dz * sw, z = c.z + dy * sw + dz * cw;
            float data[8] = {m.p.x + cy * l[0] + sy * z, m.p.y - 1.6f + y, m.p.z + sy * l[0] - cy * z,
                (float)cu, (float)cv, (float)layer, sun, 0.85f};
            out.insert(out.end(), data, data + 8);
        }
    }
}

void buildMobs() {
    std::vector<float> o;
    for (const Mob& m : mobs) {
        float sw = std::sin(m.walk) * 0.6f;
        for (int k = -1; k <= 1; k += 2) {
            if (m.kind) {
                box(o, m, {k * .13f, .37f, 0}, {.12f, .37f, .12f}, k * sw, .74f, 8);
                box(o, m, {k * .38f, 1.15f, 0}, {.11f, .35f, .11f}, -1.5f + k * sw * .2f, 1.4f, 7);
                box(o, m, {k * .1f, 1.76f, .26f}, {.05f, .03f, .01f}, 0, 0, 3);
            } else {
                box(o, m, {k * .2f, .17f, .3f}, {.09f, .17f, .09f}, k * sw, .34f, 6);
                box(o, m, {k * .2f, .17f, -.3f}, {.09f, .17f, .09f}, -k * sw, .34f, 6);
                box(o, m, {k * .1f, .76f, .79f}, {.04f, .04f, .01f}, 0, 0, 3);
            }
        }
        if (m.kind) {
            box(o, m, {0, 1.11f, 0}, {.25f, .37f, .14f}, 0, 0, 8);
            box(o, m, {0, 1.72f, 0}, {.25f, .25f, .25f}, 0, 0, 7);
        } else {
            box(o, m, {0, .58f, 0}, {.3f, .25f, .45f}, 0, 0, 6);
            box(o, m, {0, .7f, .6f}, {.22f, .22f, .18f}, 0, 0, 6);
            box(o, m, {0, .62f, .81f}, {.09f, .06f, .04f}, 0, 0, 6);
        }
    }
    upload(mobMesh, o);
}

void act(V3 d, int action) {
    if (action == 1)
        for (size_t i = 0; i < mobs.size(); i++) {
            Mob& m = mobs[i];
            V3 c = {m.p.x - eye.x, m.p.y - 0.9f - eye.y, m.p.z - eye.z};
            float t = c.x * d.x + c.y * d.y + c.z * d.z;
            float ex = c.x - d.x * t, ey = c.y - d.y * t, ez = c.z - d.z * t;
            if (t < 0 || t > 4 || ex * ex + ey * ey + ez * ez > 0.64f) continue;
            m.hp -= 3; m.vy = 5;
            if (m.hp <= 0) {
                if (m.kind == 0) hp = std::min(20, hp + 6); // pork heals
                mobs.erase(mobs.begin() + i);
            }
            return;
        }
    int px = 0, py = -1, pz = 0;
    for (float t = 0; t < 6; t += 0.02f) {
        int x = (int)std::floor(eye.x + d.x * t), y = (int)std::floor(eye.y + d.y * t), z = (int)std::floor(eye.z + d.z * t);
        if (!solid(x, y, z)) { px = x; py = y; pz = z; continue; }
        if (action == 1) {
            if (world[x][y][z] == BEDROCK) return;
            inv[world[x][y][z]]++;
            world[x][y][z] = AIR;
        } else {
            if (!inside(px, py, pz) || inv[sel] <= 0) return;
            world[px][py][pz] = sel;
            if (collides(eye)) { world[px][py][pz] = AIR; return; }
            inv[sel]--;
            x = px; z = pz;
        }
        for (int cx = x / CS - 1; cx <= x / CS + 1; cx++)
            for (int cz = z / CS - 1; cz <= z / CS + 1; cz++)
                if (cx >= 0 && cz >= 0 && cx < CN && cz < CN) mesh(cx, cz);
        return;
    }
}
} // namespace

extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_save(JNIEnv*, jobject) {
    FILE* f = fopen(savePath.c_str(), "wb");
    if (!f) return;
    fwrite(world, 1, sizeof world, f); fwrite(inv, 1, sizeof inv, f);
    fwrite(&hp, sizeof hp, 1, f); fwrite(&eye, sizeof eye, 1, f);
    fclose(f);
}

extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_open(JNIEnv* env, jobject o, jstring path, jint worldSeed) {
    const char* c = env->GetStringUTFChars(path, nullptr);
    savePath = c;
    env->ReleaseStringUTFChars(path, c);
    seed = worldSeed; hp = 20; velY = 0; sel = DIRT;
    memset(world, 0, sizeof world); memset(inv, 0, sizeof inv);
    FILE* f = fopen(savePath.c_str(), "rb");
    bool ok = f && fread(world, 1, sizeof world, f) == sizeof world && fread(inv, 1, sizeof inv, f) == sizeof inv
        && fread(&hp, sizeof hp, 1, f) == 1 && fread(&eye, sizeof eye, 1, f) == 1;
    if (f) fclose(f);
    if (!ok) {
        memset(world, 0, sizeof world);
        generate();
        eye = spawn();
        Java_com_rohan_questara_Native_save(env, o);
    }
    spawnMobs();
}

extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_select(JNIEnv*, jobject) {
    do sel = sel % 5 + 1; while (sel == BEDROCK);
}

extern "C" JNIEXPORT jint JNICALL Java_com_rohan_questara_Native_stat(JNIEnv*, jobject, jint i) {
    return i == 0 ? hp : i == 1 ? sel : inv[sel];
}

extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_init(JNIEnv*, jobject) {
    mobMesh = Chunk();
    prog = program(VS, FS);
    skyProg = program(SKY_VS, SKY_FS);
    makeTextures();
    for (int x = 0; x < CN; x++)
        for (int z = 0; z < CN; z++) { chunks[x][z] = Chunk(); mesh(x, z); }
    last = std::chrono::steady_clock::now();
}

extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_resize(JNIEnv*, jobject, jint w, jint h) {
    screenW = w; screenH = h; aspect = (float)w / h;
    glViewport(0, 0, w, h);
}

extern "C" JNIEXPORT void JNICALL Java_com_rohan_questara_Native_frame(
        JNIEnv*, jobject, jfloat mx, jfloat my, jfloat lx, jfloat ly, jboolean jump, jint action) {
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
    else {
        if (velY < -12) hp -= (int)(-velY - 11); // fall damage
        onGround = velY < 0; velY = 0;
    }
    clockT += dt; regen += dt;
    if (regen > 4) { regen = 0; hp = std::min(20, hp + 1); }
    updateMobs(dt);
    if (action) act(f, action);
    if (hp <= 0) { eye = spawn(); hp = 20; velY = 0; memset(inv, 0, sizeof inv); }
    buildMobs();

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
    glUniform3f(glGetUniformLocation(skyProg, "uEye"), eye.x, eye.y, eye.z);
    glUniform1f(glGetUniformLocation(skyProg, "uTime"), clockT);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    glUseProgram(prog);
    glUniformMatrix4fv(glGetUniformLocation(prog, "uMvp"), 1, GL_FALSE, m);
    glUniform3f(glGetUniformLocation(prog, "uEye"), eye.x, eye.y, eye.z);
    glUniform1f(glGetUniformLocation(prog, "uTime"), clockT);
    glBindTexture(GL_TEXTURE_2D_ARRAY, tex);
    glBindVertexArray(mobMesh.vao);
    glDrawArrays(GL_TRIANGLES, 0, mobMesh.count);
    for (int x = 0; x < CN; x++)
        for (int z = 0; z < CN; z++) {
            V3 c = {(x + 0.5f) * CS - eye.x, H * 0.25f - eye.y, (z + 0.5f) * CS - eye.z};
            if (dot(f, c) < -20 || c.x * c.x + c.z * c.z > 110 * 110) continue; // behind or lost in fog
            glBindVertexArray(chunks[x][z].vao);
            glDrawArrays(GL_TRIANGLES, 0, chunks[x][z].count);
        }

    // Crosshair
    glEnable(GL_SCISSOR_TEST);
    glClearColor(1, 1, 1, 1);
    int hx = screenW / 2, hy = screenH / 2;
    glScissor(hx - 16, hy - 2, 32, 4); glClear(GL_COLOR_BUFFER_BIT);
    glScissor(hx - 2, hy - 16, 4, 32); glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
}
