#include <xtl.h>
#include <d3d9.h>
#include <d3dx9.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>


static IDirect3D9* g_d3d = NULL;
static IDirect3DDevice9* g_device = NULL;
static IDirect3DVertexShader9* g_vertexShader = NULL;
static IDirect3DPixelShader9* g_pixelShader = NULL;
static IDirect3DVertexDeclaration9* g_vertexDecl = NULL;
static D3DPRESENT_PARAMETERS g_pp;

static const char* g_vertexShaderSource =
    "struct VS_IN { float3 Pos : POSITION0; float4 Col : COLOR0; };\n"
    "struct VS_OUT { float4 Pos : POSITION0; float4 Col : COLOR0; };\n"
    "float4x4 ViewProjection : register(c0);\n"
    "VS_OUT main(VS_IN i) { VS_OUT o; o.Pos = mul(float4(i.Pos, 1.0f), ViewProjection); o.Col = i.Col; return o; }\n";

struct Vertex { float x, y, z, r, g, b, a; };
#define FVF_VERTEX (D3DFVF_XYZ | D3DFVF_DIFFUSE)

static const int MAX_TRUCKS = 96;
static const int MAX_SHOTS = 32;
static const float RENDER_DISTANCE = 105.0f;
static const float DESPAWN_DISTANCE = 145.0f;
static const float TRUCK_LENGTH = 18.0f;
static const float TRUCK_WIDTH = 5.0f;

struct Truck {
    float z, baseX, x, currentZ, y, phase, phaseZ, speedX, speedZ;
    float length, width, stopTimer, crashCooldown, reverseSpeed, forwardBounceSpeed;
    DWORD color;
    bool active, rollingBack;
};
struct Shot {
    D3DXVECTOR3 p, v;
    bool active;
};
static Truck trucks[MAX_TRUCKS];
static Shot shots[MAX_SHOTS];

static D3DXVECTOR3 player(0, 3.05f, 0);
static D3DXVECTOR3 velocity(0, 0, 0);
static float yaw = 0.0f, pitch = 0.0f;
static float runTime = 0.0f, bestDistance = 0.0f;
static float nextTruckZ = 0.0f, shotTimer = 2.0f;
static bool grounded = false, gameOver = false, inMenu = true;
static int groundedTruck = -1;
static DWORD lastButtons = 0;
static XINPUT_STATE pad;

static float Clamp(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}
static float Deadzone(SHORT v) {
    float f = (float)v / 32767.0f;
    return fabsf(f) < 0.16f ? 0.0f : f;
}
static DWORD MixColor(DWORD a, DWORD b) { return (a + b) / 2; }

// A continuous centerline function bends the endless route left and right.
// The terrain, traffic, and player all follow this same curve.
static float RoadOffset(float z) {
    // Subtract the curve's value at the start so the first truck and player
    // both begin exactly at world X=0.
    const float startOffset = sinf(1.1f) * 7.0f;
    // Broad sweeping bends with a tighter secondary curve layered over them.
    // The stronger lateral displacement makes the road visibly snake while
    // keeping its tangent smooth enough for trucks to follow naturally.
    return sinf(z * 0.012f) * 18.0f
         + sinf(z * 0.027f + 1.1f) * 7.0f - startOffset;
}

// Used by player movement before the rendering helpers are defined below.
static float RoadHeading(float z);

static void AddTruck(float z, float laneX) {
    for (int i = 0; i < MAX_TRUCKS; ++i) {
        if (!trucks[i].active) {
            Truck& t = trucks[i];
            t.z = z;
            t.baseX = laneX;
            t.x = RoadOffset(z) + t.baseX;
            t.currentZ = z;
            t.y = 0.0f;
            t.phase = (float)(rand() % 628) / 100.0f;
            t.phaseZ = (float)(rand() % 628) / 100.0f;
            t.stopTimer = 0.0f;
            t.crashCooldown = 0.0f;
            t.reverseSpeed = 0.0f;
            t.forwardBounceSpeed = 0.0f;
            t.rollingBack = false;
            t.speedX = 0.45f + (float)(rand() % 70) / 100.0f;
            t.speedZ = 0.30f + (float)(rand() % 65) / 100.0f;
            t.length = TRUCK_LENGTH + (float)(rand() % 40) / 10.0f;
            t.width = TRUCK_WIDTH;
            t.color = D3DCOLOR_XRGB(35 + rand()%55, 75 + rand()%65, 125 + rand()%85);
            t.active = true;
            return;
        }
    }
}

static void AddTruckRow(float z) {
    int count = 2 + rand()%2;
    bool used[3] = { false, false, false };
    for (int n = 0; n < count; ++n) {
        int lane;
        do { lane = rand()%3; } while (used[lane]);
        used[lane] = true;
        AddTruck(z, (float)(lane-1)*8.5f);
    }
}

// Gap-refill rows must have at least 1.5 truck widths of lateral center
// clearance from existing traffic wherever their trailer footprints overlap.
static bool AddTruckRowInGap(float z) {
    const float minimumHorizontalSpace = TRUCK_WIDTH * 1.5f;
    bool available[3] = { true, true, true };
    int laneOrder[3] = { 0, 1, 2 };
    int availableCount = 0;

    for (int lane = 0; lane < 3; ++lane) {
        float candidateX = RoadOffset(z) + (float)(lane-1)*8.5f;
        for (int i = 0; i < MAX_TRUCKS; ++i) {
            Truck& other = trucks[i];
            if (!other.active) continue;
            float longitudinalDistance = fabsf(other.currentZ - z);
            float requiredLongitudinal = (other.length + TRUCK_LENGTH) * 0.5f;
            if (longitudinalDistance < requiredLongitudinal &&
                fabsf(other.x - candidateX) < minimumHorizontalSpace) {
                available[lane] = false;
                break;
            }
        }
        if (available[lane]) laneOrder[availableCount++] = lane;
    }

    if (availableCount < 2) return false;

    // Randomize the eligible lanes, then fill one or two of them. This avoids
    // placing a replacement row directly alongside nearby traffic.
    for (int i = availableCount-1; i > 0; --i) {
        int j = rand() % (i+1);
        int tmp = laneOrder[i];
        laneOrder[i] = laneOrder[j];
        laneOrder[j] = tmp;
    }
    int count = availableCount >= 2 ? 2 + rand()%2 : 1;
    if (count > availableCount) count = availableCount;
    for (int n = 0; n < count; ++n)
        AddTruck(z, (float)(laneOrder[n]-1)*8.5f);
    return true;
}
static void ResetGame() {
    memset(trucks, 0, sizeof(trucks));
    memset(shots, 0, sizeof(shots));
    player = D3DXVECTOR3(0, 3.05f, 0);
    velocity = D3DXVECTOR3(0, 0, 0);
    yaw = pitch = runTime = 0;
    nextTruckZ = 0;
    shotTimer = 2.0f;
    grounded = true;
    groundedTruck = 0;
    gameOver = false;
    AddTruck(0.0f, 0.0f);
    AddTruck(0.0f, 8.5f);
    nextTruckZ = 28.0f;
    for (int row = 0; row < 8; ++row) {
        AddTruckRow(nextTruckZ);
        nextTruckZ += 28.0f + (float)(rand()%65)/10.0f;
    }
    // Give the player a stable, centered starting truck.
    trucks[0].baseX = 0.0f;
    trucks[0].x = 0.0f;
    trucks[0].phase = 0.0f;
    trucks[0].phaseZ = 0.0f;
    trucks[0].speedX = 0.35f;
    trucks[0].speedZ = 0.35f;
    trucks[0].currentZ = 0.0f;
    trucks[0].x = 0.0f;
    // Lock the initial player onto the first trailer immediately. This avoids
    // a one-frame gravity drop before the landing test has run.
    player.x = trucks[0].x;
    player.y = 3.05f;
    grounded = true;
    groundedTruck = 0;
}
static void SpawnShot() {
    for (int i = 0; i < MAX_SHOTS; ++i) {
        if (!shots[i].active) {
            Shot& s = shots[i];
            s.p = D3DXVECTOR3(player.x + (float)(rand()%17-8), 4.0f + (float)(rand()%30)/10.0f, player.z + 48.0f);
            D3DXVECTOR3 target(player.x, 3.8f, player.z + 2.0f);
            s.v = target - s.p;
            D3DXVec3Normalize(&s.v, &s.v);
            s.v *= 15.0f + (float)(rand()%60)/10.0f;
            s.active = true;
            break;
        }
    }
}
static void Update(float dt) {
    runTime += dt;
    XINPUT_STATE now;
    ZeroMemory(&now, sizeof(now));
    XInputGetState(0, &now);
    DWORD b = now.Gamepad.wButtons;
    bool jumpPressed = (now.Gamepad.bRightTrigger > 100) ||
        ((b & XINPUT_GAMEPAD_A) && !(lastButtons & XINPUT_GAMEPAD_A));
    bool restartPressed = (b & XINPUT_GAMEPAD_START) && !(lastButtons & XINPUT_GAMEPAD_START);
    lastButtons = b;

    if (inMenu) {
        if (restartPressed || jumpPressed) { inMenu = false; ResetGame(); }
        return;
    }
    if (gameOver) {
        if (restartPressed || jumpPressed) { inMenu = true; ResetGame(); }
        return;
    }

    float lx = Deadzone(now.Gamepad.sThumbLX);
    float ly = Deadzone(now.Gamepad.sThumbLY);
    float rx = Deadzone(now.Gamepad.sThumbRX);
    float ry = Deadzone(now.Gamepad.sThumbRY);
    yaw += rx * dt * 2.2f;
    pitch = Clamp(pitch + ry * dt * 1.4f, -0.65f, 0.65f);

    float forward = ly;
    if (b & XINPUT_GAMEPAD_DPAD_UP) forward = 1.0f;
    if (b & XINPUT_GAMEPAD_DPAD_DOWN) forward = -1.0f;
    if (b & XINPUT_GAMEPAD_DPAD_LEFT) lx = -1.0f;
    if (b & XINPUT_GAMEPAD_DPAD_RIGHT) lx = 1.0f;
    float roadYaw = RoadHeading(player.z);
    float steeringYaw = yaw + roadYaw;
    D3DXVECTOR3 wish(sinf(steeringYaw)*forward + cosf(steeringYaw)*lx, 0,
                     cosf(steeringYaw)*forward - sinf(steeringYaw)*lx);
    if (D3DXVec3Length(&wish) > 0.01f) D3DXVec3Normalize(&wish, &wish);
    float accel = grounded ? 50.0f : 22.0f;
    velocity.x += wish.x * accel * dt;
    velocity.z += wish.z * accel * dt;
    velocity.x *= grounded ? 0.86f : 0.985f;
    velocity.z *= grounded ? 0.90f : 0.992f;
    velocity.x = Clamp(velocity.x, -20.0f, 20.0f);
    velocity.z = Clamp(velocity.z, -14.0f, 26.0f);

    // Move the trucks first, retaining their previous positions so a player
    // standing on one is carried by its horizontal and forward/back motion.
    float oldX[MAX_TRUCKS], oldZ[MAX_TRUCKS];
    for (int i = 0; i < MAX_TRUCKS; ++i) {
        Truck& t = trucks[i];
        oldX[i] = t.x;
        oldZ[i] = t.currentZ;
        if (!t.active) continue;
        if (t.crashCooldown > 0.0f) t.crashCooldown -= dt;
        if (t.rollingBack) {
            // An engine-dead truck gradually rolls backward down the route.
            // The road itself is stationary in simulation space, so use a
            // consistent downhill roll speed as the road-relative target.
            const float roadRollSpeed = 5.0f;
            const float rollAcceleration = 3.45f;
            t.reverseSpeed = Clamp(t.reverseSpeed + rollAcceleration * dt, 0.0f, roadRollSpeed);
            t.currentZ -= t.reverseSpeed * dt;
            t.x = RoadOffset(t.currentZ) + t.baseX;
            continue;
        }
        if (t.forwardBounceSpeed > 0.0f) {
            // A truck that survives a head-on impact is kicked forward. The
            // impulse fades smoothly instead of making it drift forever.
            t.z += t.forwardBounceSpeed * dt;
            t.forwardBounceSpeed = Clamp(t.forwardBounceSpeed - 1.5f * dt, 0.0f, 2.0f);
        }
        if (t.stopTimer > 0.0f) {
            t.stopTimer -= dt;
            if (t.stopTimer <= 0.0f) {
                t.stopTimer = 0.0f;
                t.phase = -runTime * t.speedX;
                t.phaseZ = -runTime * t.speedZ;
            } else {
                continue; // A crashed truck can remain stopped for several seconds.
            }
        }
        float phase = runTime * t.speedX + t.phase;
        t.currentZ = t.z + sinf(runTime * t.speedZ + t.phaseZ) * 1.35f;
        t.x = RoadOffset(t.currentZ) + t.baseX + sinf(phase) * 2.4f;
    }
    // Trucks can collide when their sideways motion brings neighboring lanes
    // together. Impacts separate them, reverse their lateral motion, and can
    // leave one truck temporarily stalled.
    for (int i = 0; i < MAX_TRUCKS; ++i) {
        Truck& a = trucks[i];
        if (!a.active || a.crashCooldown > 0.0f) continue;
        for (int j = i + 1; j < MAX_TRUCKS; ++j) {
            Truck& b = trucks[j];
            if (!b.active || b.crashCooldown > 0.0f) continue;
            float dx = b.x - a.x;
            float dz = b.currentZ - a.currentZ;
            float overlapX = (a.width + b.width) * 0.5f - fabsf(dx);
            float overlapZ = (a.length + b.length) * 0.5f - fabsf(dz);
            if (overlapX > 0.0f && overlapZ > 0.0f) {
                float direction = dx < 0.0f ? -1.0f : 1.0f;
                if (fabsf(dx) < 0.01f) direction = ((i + j) & 1) ? 1.0f : -1.0f;
                float push = overlapX * 0.5f + 0.12f;
                a.x -= direction * push;
                b.x += direction * push;
                a.baseX -= direction * push;
                b.baseX += direction * push;
                a.crashCooldown = b.crashCooldown = 1.1f;
                a.speedX = -a.speedX;
                b.speedX = -b.speedX;
                a.phase = asinf(Clamp((a.x - RoadOffset(a.currentZ) - a.baseX) / 2.4f, -1.0f, 1.0f)) - runTime * a.speedX;
                b.phase = asinf(Clamp((b.x - RoadOffset(b.currentZ) - b.baseX) / 2.4f, -1.0f, 1.0f)) - runTime * b.speedX;
                // A rollback truck hitting the front of a normal truck has
                // a 50% chance to cause another engine failure. If the struck
                // truck survives, it is knocked forward at 2 units/s.
                // A rollback truck moves toward decreasing Z and hits
                // the rear-facing side of traffic at a lower Z. A rebounding
                // truck moves toward increasing Z and can hit traffic ahead.
                bool aHitsFrontOfB =
                    (a.rollingBack && !b.rollingBack && a.currentZ > b.currentZ) ||
                    (a.forwardBounceSpeed > 0.0f && !b.rollingBack && a.currentZ < b.currentZ);
                bool bHitsFrontOfA =
                    (b.rollingBack && !a.rollingBack && b.currentZ > a.currentZ) ||
                    (b.forwardBounceSpeed > 0.0f && !a.rollingBack && b.currentZ < a.currentZ);
                if (aHitsFrontOfB) {
                    a.reverseSpeed = 1.0f;
                    if (rand() % 100 < 50) {
                        b.rollingBack = true;
                        b.reverseSpeed = 2.0f;
                        b.forwardBounceSpeed = 0.0f;
                        b.stopTimer = 0.0f;
                    } else {
                        // The crashed truck itself rebounds forward. Switch
                        // it back to forward travel and synchronize its base
                        // Z so the normal oscillation update remains continuous.
                        a.rollingBack = false;
                        a.reverseSpeed = 0.0f;
                        a.z = a.currentZ - sinf(runTime * a.speedZ + a.phaseZ) * 1.35f;
                        a.forwardBounceSpeed = 2.0f;
                    }
                } else if (bHitsFrontOfA) {
                    b.reverseSpeed = 1.0f;
                    if (rand() % 100 < 50) {
                        a.rollingBack = true;
                        a.reverseSpeed = 2.0f;
                        a.forwardBounceSpeed = 0.0f;
                        a.stopTimer = 0.0f;
                    } else {
                        b.rollingBack = false;
                        b.reverseSpeed = 0.0f;
                        b.z = b.currentZ - sinf(runTime * b.speedZ + b.phaseZ) * 1.35f;
                        b.forwardBounceSpeed = 2.0f;
                    }
                } else {
                    // A sideways crash has one 25% event chance to disable
                    // exactly one of the two trucks, rather than rolling a
                    // separate failure chance for both vehicles.
                    bool crashOne = rand() % 100 < 25;
                    if (crashOne) {
                        Truck& failed = (rand() & 1) ? a : b;
                        if (!failed.rollingBack) {
                            failed.rollingBack = true;
                            failed.reverseSpeed = 0.0f;
                            failed.forwardBounceSpeed = 0.0f;
                            failed.stopTimer = 0.0f;
                        }
                    } else {
                        if (!a.rollingBack && rand() % 100 < 55)
                            a.stopTimer = 2.0f + (float)(rand()%40)/10.0f;
                        if (!b.rollingBack && rand() % 100 < 35)
                            b.stopTimer = 1.5f + (float)(rand()%45)/10.0f;
                    }
                }
            }
        }
    }

    if (grounded && groundedTruck >= 0 && groundedTruck < MAX_TRUCKS &&
        trucks[groundedTruck].active) {
        player.x += trucks[groundedTruck].x - oldX[groundedTruck];
        player.z += trucks[groundedTruck].currentZ - oldZ[groundedTruck];
    }

    if (jumpPressed && grounded) {
        velocity.y = 8.6f;
        grounded = false;
        groundedTruck = -1;
    }
    velocity.y -= 19.0f * dt;
    float previousPlayerZ = player.z;
    player += velocity * dt;
    // Follow the curved terrain. This lateral displacement creates a visible
    // side jolt as the route enters and exits long bends.
    player.x += RoadOffset(player.z) - RoadOffset(previousPlayerZ);

    grounded = false;
    int landedTruck = -1;
    for (int i = 0; i < MAX_TRUCKS; ++i) {
        Truck& t = trucks[i];
        if (!t.active) continue;
        float truckZ = t.currentZ;
        if (player.z > truckZ - t.length*0.5f && player.z < truckZ + t.length*0.5f &&
            fabsf(player.x - t.x) < t.width*0.5f + 0.55f &&
            player.y <= 3.10f && player.y >= 2.85f && velocity.y <= 0.0f) {
            player.y = 3.05f;
            velocity.y = 0;
            grounded = true;
            landedTruck = i;
        }
        if (player.z - t.z > DESPAWN_DISTANCE) t.active = false;
    }
    groundedTruck = grounded ? landedTruck : -1;

    while (nextTruckZ < player.z + RENDER_DISTANCE + 45.0f) {
        AddTruckRow(nextTruckZ);
        nextTruckZ += 28.0f + (float)(rand()%65)/10.0f;
    }

    // Traffic can become sparse after a chain of engine failures: rollback
    // trucks travel against the route and must not count as usable traffic.
    // Treat the player's current position as the rear edge of the traffic
    // stream, then bridge any genuinely large gap between forward-going rows.
    // A row is inserted at the center of a gap once its clear length exceeds
    // 1.5 average truck lengths. Newly inserted rows are considered immediately,
    // preventing repeated rows from being stacked at the same position.
    const float minimumClearGap = TRUCK_LENGTH * 1.5f;
    const float rowSeparation = 10.0f;
    for (int pass = 0; pass < 12; ++pass) {
        bool inserted = false;
        float anchorZ = player.z;
        float anchorLength = TRUCK_LENGTH;
        int anchorIndex = -1;

        // Find the nearest forward-moving truck row after the player.
        float nearestZ = 1000000.0f;
        float nearestLength = TRUCK_LENGTH;
        for (int i = 0; i < MAX_TRUCKS; ++i) {
            Truck& t = trucks[i];
            if (!t.active || t.rollingBack) continue;
            if (t.currentZ <= player.z + 8.0f) continue;
            if (t.currentZ < nearestZ) {
                nearestZ = t.currentZ;
                nearestLength = t.length;
            }
        }
        float rearEdge = player.z + anchorLength * 0.5f;
        float frontEdge = nearestZ - nearestLength * 0.5f;
        if (nearestZ < 999999.0f && frontEdge - rearEdge > minimumClearGap) {
            float fillZ = (rearEdge + frontEdge) * 0.5f;
            if (fillZ > player.z + 12.0f) {
                inserted = AddTruckRowInGap(fillZ);
            }
        }

        // Check gaps between existing forward-moving rows. Rows are clustered
        // by Z so the several trucks in one row are not mistaken for gaps.
        for (int i = 0; i < MAX_TRUCKS && !inserted; ++i) {
            Truck& a = trucks[i];
            if (!a.active || a.rollingBack) continue;
            float nextZ = 1000000.0f;
            float nextLength = TRUCK_LENGTH;
            for (int j = 0; j < MAX_TRUCKS; ++j) {
                Truck& b = trucks[j];
                if (i == j || !b.active || b.rollingBack) continue;
                float delta = b.currentZ - a.currentZ;
                if (delta <= rowSeparation) continue;
                if (b.currentZ < nextZ) {
                    nextZ = b.currentZ;
                    nextLength = b.length;
                }
            }
            if (nextZ < 999999.0f) {
                float clearGap = (nextZ - nextLength*0.5f) -
                                 (a.currentZ + a.length*0.5f);
                if (clearGap > minimumClearGap) {
                    float fillZ = (a.currentZ + a.length*0.5f +
                                   nextZ - nextLength*0.5f) * 0.5f;
                    if (fillZ > player.z + 12.0f) {
                        inserted = AddTruckRowInGap(fillZ);
                    }
                }
            }
        }
        if (!inserted) break;
    }

    shotTimer -= dt;
    if (shotTimer <= 0.0f) {
        SpawnShot();
        shotTimer = Clamp(2.6f - player.z * 0.0015f, 0.85f, 2.6f);
    }
    for (int i = 0; i < MAX_SHOTS; ++i) {
        Shot& s = shots[i];
        if (!s.active) continue;
        s.p += s.v * dt;
        D3DXVECTOR3 shotDelta = s.p - player;
        if (D3DXVec3Length(&shotDelta) < 1.05f) gameOver = true;
        if (s.p.z < player.z - 15 || s.p.z > player.z + 100) s.active = false;
    }
    if (player.y < -12.0f || player.z < -15.0f) gameOver = true;
    if (player.z > bestDistance) bestDistance = player.z;
}

static void DrawBoxRotated(float x, float y, float z, float sx, float sy, float sz, float angle, DWORD color) {
    float x0=-sx*0.5f, x1=sx*0.5f, y0=y, y1=y+sy, z0=-sz*0.5f, z1=sz*0.5f;
    float cs=cosf(angle), sn=sinf(angle);
    Vertex v[36];
    const float local[8][3] = {{x0,y0,z0},{x1,y0,z0},{x1,y1,z0},{x0,y1,z0},
                               {x0,y0,z1},{x1,y0,z1},{x1,y1,z1},{x0,y1,z1}};
    float p[8][3];
    for (int n=0; n<8; ++n) {
        p[n][0]=x+local[n][0]*cs+local[n][2]*sn;
        p[n][1]=local[n][1];
        p[n][2]=z-local[n][0]*sn+local[n][2]*cs;
    }
    const int idx[36] = {0,2,1,0,3,2, 4,5,6,4,6,7, 0,1,5,0,5,4,
                         3,7,6,3,6,2, 1,2,6,1,6,5, 0,4,7,0,7,3};
    // Fixed directional sun. Each triangle gets its own diffuse multiplier,
    // approximating flat polygon lighting without hardware fixed-function lights.
    D3DXVECTOR3 sunDir(-0.38f, 0.84f, -0.39f);
    D3DXVec3Normalize(&sunDir, &sunDir);
    float baseR = (float)((color >> 16) & 255) / 255.0f;
    float baseG = (float)((color >> 8) & 255) / 255.0f;
    float baseB = (float)(color & 255) / 255.0f;
    for (int tri=0; tri<12; ++tri) {
        int ia=idx[tri*3], ib=idx[tri*3+1], ic=idx[tri*3+2];
        D3DXVECTOR3 a(p[ia][0],p[ia][1],p[ia][2]);
        D3DXVECTOR3 b(p[ib][0],p[ib][1],p[ib][2]);
        D3DXVECTOR3 c(p[ic][0],p[ic][1],p[ic][2]);
        D3DXVECTOR3 e1=b-a, e2=c-a, normal;
        D3DXVec3Cross(&normal,&e1,&e2);
        D3DXVec3Normalize(&normal,&normal);
        float diffuse = D3DXVec3Dot(&normal,&sunDir);
        if (diffuse < 0.0f) diffuse = 0.0f;
        float light = 0.30f + diffuse * 0.70f;
        for (int corner=0; corner<3; ++corner) {
            int n=idx[tri*3+corner];
            Vertex& out=v[tri*3+corner];
            out.x=p[n][0]; out.y=p[n][1]; out.z=p[n][2];
            out.r=baseR*light; out.g=baseG*light; out.b=baseB*light; out.a=1.0f;
        }
    }
    g_device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 12, v, sizeof(Vertex));
}
static void DrawBox(float x, float y, float z, float sx, float sy, float sz, DWORD color) {
    DrawBoxRotated(x,y,z,sx,sy,sz,0.0f,color);
}

// Draw a camera-centered spherical sky. The lower hemisphere uses the exact
// vertex color produced by the grass top-face lighting, so its horizon blends
// into the endless green ground instead of revealing a blue/green seam.
static void DrawSkySphere(float cx, float cy, float cz, float radius) {
    const int rings = 12, slices = 24;
    Vertex verts[rings * slices * 6];
    int count = 0;
    const float grassLight = 0.30f + 0.84f * 0.70f;
    for (int r = 0; r < rings; ++r) {
        float lat0 = -D3DX_PI*0.5f + D3DX_PI*(float)r/(float)rings;
        float lat1 = -D3DX_PI*0.5f + D3DX_PI*(float)(r+1)/(float)rings;
        for (int q = 0; q < slices; ++q) {
            float lon0 = 2.0f*D3DX_PI*(float)q/(float)slices;
            float lon1 = 2.0f*D3DX_PI*(float)(q+1)/(float)slices;
            float p[4][3] = {
                { cosf(lat0)*sinf(lon0), sinf(lat0), cosf(lat0)*cosf(lon0) },
                { cosf(lat0)*sinf(lon1), sinf(lat0), cosf(lat0)*cosf(lon1) },
                { cosf(lat1)*sinf(lon1), sinf(lat1), cosf(lat1)*cosf(lon1) },
                { cosf(lat1)*sinf(lon0), sinf(lat1), cosf(lat1)*cosf(lon0) }
            };
            float midY = sinf((lat0+lat1)*0.5f);
            bool grass = midY < 0.0f;
            float cr = grass ? (48.0f*grassLight/255.0f) : (110.0f/255.0f);
            float cg = grass ? (105.0f*grassLight/255.0f) : (170.0f/255.0f);
            float cb = grass ? (55.0f*grassLight/255.0f) : (220.0f/255.0f);
            const int order[6] = {0,1,2,0,2,3};
            for (int k = 0; k < 6; ++k) {
                int n = order[k];
                Vertex& v = verts[count++];
                v.x = cx + p[n][0]*radius;
                v.y = cy + p[n][1]*radius;
                v.z = cz + p[n][2]*radius;
                v.r = cr; v.g = cg; v.b = cb; v.a = 1.0f;
            }
        }
    }
    g_device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, count/3, verts, sizeof(Vertex));
}

// A tessellated sphere used for the sun; unlike the old cube it has no
// collision or world-object behavior and is only part of the sky scenery.
static void DrawSkySun(float cx, float cy, float cz, float radius) {
    const int rings = 8, slices = 16;
    Vertex verts[rings * slices * 6];
    int count = 0;
    for (int r = 0; r < rings; ++r) {
        float lat0 = -D3DX_PI*0.5f + D3DX_PI*(float)r/(float)rings;
        float lat1 = -D3DX_PI*0.5f + D3DX_PI*(float)(r+1)/(float)rings;
        for (int q = 0; q < slices; ++q) {
            float lon0 = 2.0f*D3DX_PI*(float)q/(float)slices;
            float lon1 = 2.0f*D3DX_PI*(float)(q+1)/(float)slices;
            float p[4][3] = {
                { cosf(lat0)*sinf(lon0), sinf(lat0), cosf(lat0)*cosf(lon0) },
                { cosf(lat0)*sinf(lon1), sinf(lat0), cosf(lat0)*cosf(lon1) },
                { cosf(lat1)*sinf(lon1), sinf(lat1), cosf(lat1)*cosf(lon1) },
                { cosf(lat1)*sinf(lon0), sinf(lat1), cosf(lat1)*cosf(lon0) }
            };
            const int order[6] = {0,1,2,0,2,3};
            for (int k = 0; k < 6; ++k) {
                int n = order[k];
                Vertex& v = verts[count++];
                v.x = cx + p[n][0]*radius;
                v.y = cy + p[n][1]*radius;
                v.z = cz + p[n][2]*radius;
                v.r = 1.0f; v.g = 0.88f; v.b = 0.40f; v.a = 1.0f;
            }
        }
    }
    g_device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, count/3, verts, sizeof(Vertex));
}
static float RoadHeading(float z) {
    // Derivative of RoadOffset(z), expressed as the heading of the road's
    // local forward axis. A centered difference keeps this robust if the
    // centerline formula is adjusted later.
    const float sample = 0.5f;
    float slope = (RoadOffset(z+sample)-RoadOffset(z-sample))/(2.0f*sample);
    return atanf(slope);
}
static unsigned char FontRow(char c, int row) {
    static const unsigned char font[36][7] = {
        {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},
        {30,17,17,17,17,17,30},{31,16,16,30,16,16,31},{31,16,16,30,16,16,16},
        {14,17,16,23,17,17,15},{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},
        {7,2,2,2,18,18,12},{17,18,20,24,20,18,17},{16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},
        {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30},{31,4,4,4,4,4,4},{17,17,17,17,17,17,14},
        {17,17,17,17,17,10,4},{17,17,17,21,21,21,10},{17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4},{31,1,2,4,8,16,31},
        {14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},
        {30,1,1,14,1,1,30},{2,6,10,18,31,2,2},{31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},
        {14,17,17,15,1,1,14}
    };
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if (c >= 'A' && c <= 'Z') return font[c-'A'][row];
    if (c >= '0' && c <= '9') return font[26+c-'0'][row];
    if (c == ':') return row == 2 || row == 5 ? 4 : 0;
    if (c == '.') return row == 6 ? 4 : 0;
    if (c == '-') return row == 3 ? 14 : 0;
    if (c == '/') return (unsigned char)(1 << (row < 5 ? 4-row : 0));
    return 0;
}
static void HudVertex(Vertex* v, float px, float py, DWORD color) {
    v->x = px * (2.0f/1280.0f) - 1.0f;
    v->y = 1.0f - py * (2.0f/720.0f);
    v->z = 0.0f;
    v->r = (float)((color >> 16) & 255) / 255.0f;
    v->g = (float)((color >> 8) & 255) / 255.0f;
    v->b = (float)(color & 255) / 255.0f;
    v->a = 1.0f;
}
static void DrawHudRect(float x, float y, float w, float h, DWORD color) {
    Vertex v[6];
    HudVertex(&v[0],x,y,color); HudVertex(&v[1],x+w,y,color); HudVertex(&v[2],x+w,y+h,color);
    HudVertex(&v[3],x,y,color); HudVertex(&v[4],x+w,y+h,color); HudVertex(&v[5],x,y+h,color);
    g_device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,2,v,sizeof(Vertex));
}
static void DrawText5x7(float x, float y, int scale, const char* str, DWORD color) {
    static Vertex verts[10000];
    int count = 0;
    for (int n=0; str[n] && count+210 < 10000; ++n) {
        for (int row=0; row<7; ++row) {
            unsigned char bits = FontRow(str[n],row);
            for (int col=0; col<5; ++col) {
                if (bits & (1 << (4-col))) {
                    float px=x+(float)(n*6+col)*scale;
                    float py=y+(float)row*scale;
                    HudVertex(&verts[count++],px,py,color);
                    HudVertex(&verts[count++],px+scale,py,color);
                    HudVertex(&verts[count++],px+scale,py+scale,color);
                    HudVertex(&verts[count++],px,py,color);
                    HudVertex(&verts[count++],px+scale,py+scale,color);
                    HudVertex(&verts[count++],px,py+scale,color);
                }
            }
        }
    }
    if (count) g_device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,count/3,verts,sizeof(Vertex));
}
static void DrawHud() {
    D3DXMATRIX identity;
    D3DXMatrixIdentity(&identity);
    g_device->SetVertexShaderConstantF(0,(const float*)&identity,4);
    if (inMenu) {
        DrawHudRect(0,0,1280,720,D3DCOLOR_XRGB(9,18,34));
        DrawHudRect(100,130,1080,460,D3DCOLOR_XRGB(19,38,62));
        DrawHudRect(100,130,1080,8,D3DCOLOR_XRGB(35,190,220));
        DrawText5x7(220,205,7,"CLUSTERTRUCK 360",D3DCOLOR_XRGB(245,250,255));
        DrawText5x7(390,330,5,"PRESS A TO START",D3DCOLOR_XRGB(70,230,180));
        DrawText5x7(320,430,3,"MOVE LEFT STICK  LOOK RIGHT STICK",D3DCOLOR_XRGB(190,210,230));
        DrawText5x7(390,475,3,"JUMP A OR RIGHT TRIGGER",D3DCOLOR_XRGB(190,210,230));
        DrawText5x7(405,540,2,"JUMP BETWEEN TRUCKS - DODGE PROJECTILES",D3DCOLOR_XRGB(255,185,80));
        return;
    }
    if (gameOver) {
        DrawHudRect(280,190,720,340,D3DCOLOR_XRGB(10,18,30));
        DrawHudRect(280,190,720,7,D3DCOLOR_XRGB(255,75,55));
        DrawText5x7(465,250,6,"GAME OVER",D3DCOLOR_XRGB(255,95,75));
        char score[32];
        sprintf(score,"SCORE %d",(int)(player.z > 0 ? player.z : 0));
        DrawText5x7(480,355,4,score,D3DCOLOR_XRGB(245,250,255));
        sprintf(score,"BEST %d",(int)bestDistance);
        DrawText5x7(480,410,3,score,D3DCOLOR_XRGB(100,220,190));
        DrawText5x7(405,475,3,"PRESS A TO RETURN",D3DCOLOR_XRGB(255,205,100));
        return;
    }
    char score[32];
    sprintf(score,"DISTANCE %d",(int)(player.z > 0 ? player.z : 0));
    DrawHudRect(28,24,300,58,D3DCOLOR_XRGB(10,20,34));
    DrawText5x7(45,39,3,score,D3DCOLOR_XRGB(255,255,255));
}

static void Render() {
    if (!g_device) return;
    g_device->Clear(0, NULL, D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER, D3DCOLOR_XRGB(110,170,220), 1.0f, 0);
    if (SUCCEEDED(g_device->BeginScene())) {
        // Render in player-relative space. As player.z increases, the world is
        // translated toward negative render Z, creating forward travel without
        // changing any simulation or collision coordinates.
        D3DXVECTOR3 eye(0.0f, player.y+1.30f, 0.0f);
        float playerRoadHeading = RoadHeading(player.z);
        float viewYaw = yaw + playerRoadHeading;
        D3DXVECTOR3 look(eye.x+sinf(viewYaw)*cosf(pitch), eye.y+sinf(pitch), eye.z+cosf(viewYaw)*cosf(pitch));
        D3DXMATRIX view, proj;
        D3DXVECTOR3 up(0,1,0);
        D3DXMatrixLookAtLH(&view, &eye, &look, &up);
        D3DXMatrixPerspectiveFovLH(&proj, D3DX_PI/3.0f, 16.0f/9.0f, 0.1f, 125.0f);
        D3DXMATRIX viewProjection;
        D3DXMatrixMultiply(&viewProjection, &view, &proj);
        D3DXMatrixTranspose(&viewProjection, &viewProjection);
        g_device->SetVertexShaderConstantF(0, (const float*)&viewProjection, 4);
        g_device->SetVertexShader(g_vertexShader);
        g_device->SetPixelShader(g_pixelShader);
        g_device->SetVertexDeclaration(g_vertexDecl);
        g_device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
        g_device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);

        // Draw the sky first, centered on the camera so it never appears to
        // move closer as the player travels. Its lower half is ground-green.
        DrawSkySphere(eye.x, eye.y, eye.z, 120.0f);
        // The sun is a distant sphere embedded in the sky, not a physical box.
        DrawSkySun(eye.x-34.0f, eye.y+38.0f, eye.z+102.0f, 3.4f);

        // Convert each world point into the player's current road-aligned frame.
        // This makes the camera look down the bend while the scenery scrolls back.
        float playerCos = cosf(playerRoadHeading);
        float playerSin = sinf(playerRoadHeading);
        const float terrainSpacing = 9.0f;
        float terrainStart = floorf((player.z - 54.0f) / terrainSpacing) * terrainSpacing;
        for (int seg = 0; seg < 21; ++seg) {
            float worldZ = terrainStart + (float)seg * terrainSpacing;
            float dx = RoadOffset(worldZ) - player.x;
            float dz = worldZ - player.z;
            float renderX = dx * playerCos - dz * playerSin;
            float renderZ = dx * playerSin + dz * playerCos;
            float relativeHeading = RoadHeading(worldZ) - playerRoadHeading;
            // The asphalt is a narrower ribbon than the grass verge. Overlapping
            // 12-unit sections at 9-unit intervals hide joins through sharp bends.
            DrawBoxRotated(renderX, -2.0f, renderZ, 110.0f, 1.5f, 12.0f,
                           relativeHeading, D3DCOLOR_XRGB(48,105,55));
            DrawBoxRotated(renderX, -0.52f, renderZ, 34.0f, 0.12f, 12.0f,
                           relativeHeading, D3DCOLOR_XRGB(48,51,56));
        }
        for (int i=0;i<MAX_TRUCKS;++i) {
            Truck& t=trucks[i];
            if (!t.active || fabsf(t.currentZ-player.z)>RENDER_DISTANCE) continue;
            float dx=t.x-player.x;
            float dz=t.currentZ-player.z;
            float tx=dx*playerCos-dz*playerSin;
            float tz=dx*playerSin+dz*playerCos;
            float truckHeading=RoadHeading(t.currentZ)-playerRoadHeading;
            // Semi-trailer: low chassis/deck with a tall enclosed cargo box.
            DrawBoxRotated(tx, -0.25f, tz, t.width, 0.65f, t.length, truckHeading, D3DCOLOR_XRGB(38,42,48));
            DrawBoxRotated(tx, 0.40f, tz, t.width*0.94f, 2.65f, t.length*0.94f, truckHeading, t.color);
            // Trailer wheels, in pairs on both sides.
            for (int axle=0; axle<3; ++axle) {
                float wz = tz - t.length*0.30f + (float)axle*t.length*0.18f;
                DrawBoxRotated(tx-t.width*0.53f, -0.18f, tz + (wz-tz), 0.42f, 0.82f, 1.15f, truckHeading, D3DCOLOR_XRGB(18,20,23));
                DrawBoxRotated(tx+t.width*0.53f, -0.18f, tz + (wz-tz), 0.42f, 0.82f, 1.15f, truckHeading, D3DCOLOR_XRGB(18,20,23));
            }
            // Tractor unit at the front of the trailer, with hood, cab and roof.
            float cabZ = tz + t.length*0.5f + 2.75f;
            DrawBoxRotated(tx, -0.18f, cabZ, 3.35f, 1.05f, 5.5f, truckHeading, D3DCOLOR_XRGB(35,48,62));
            DrawBoxRotated(tx, 0.87f, cabZ+0.35f, 3.15f, 1.85f, 3.65f, truckHeading, D3DCOLOR_XRGB(48,78,105));
            DrawBoxRotated(tx, 2.72f, cabZ+0.35f, 3.2f, 0.22f, 3.8f, truckHeading, D3DCOLOR_XRGB(28,34,42));
            // Dark front windshield and side windows make the tractor read as a cab.
            DrawBoxRotated(tx, 1.35f, cabZ+2.22f, 2.65f, 1.05f, 0.08f, truckHeading, D3DCOLOR_XRGB(18,34,48));
            DrawBoxRotated(tx-1.61f, 1.45f, cabZ+0.25f, 0.06f, 0.90f, 1.75f, truckHeading, D3DCOLOR_XRGB(20,42,58));
            DrawBoxRotated(tx+1.61f, 1.45f, cabZ+0.25f, 0.06f, 0.90f, 1.75f, truckHeading, D3DCOLOR_XRGB(20,42,58));
            DrawBoxRotated(tx-1.72f, -0.12f, cabZ+1.55f, 0.48f, 0.78f, 1.15f, truckHeading, D3DCOLOR_XRGB(16,18,20));
            DrawBoxRotated(tx+1.72f, -0.12f, cabZ+1.55f, 0.48f, 0.78f, 1.15f, truckHeading, D3DCOLOR_XRGB(16,18,20));
        }
        for (int i=0;i<MAX_SHOTS;++i) if (shots[i].active) {
            float dx=shots[i].p.x-player.x;
            float dz=shots[i].p.z-player.z;
            float sx=dx*playerCos-dz*playerSin;
            float sz=dx*playerSin+dz*playerCos;
            DrawBox(sx, shots[i].p.y, sz, 0.65f,0.65f,0.65f,D3DCOLOR_XRGB(255,55,35));
        }
        DrawHud();
        g_device->EndScene();
    }
    g_device->Present(NULL,NULL,NULL,NULL);
}
static bool InitD3D() {
    g_d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!g_d3d) return false;
    ZeroMemory(&g_pp,sizeof(g_pp));
    g_pp.BackBufferWidth=1280; g_pp.BackBufferHeight=720;
    g_pp.BackBufferFormat=D3DFMT_X8R8G8B8;
    g_pp.BackBufferCount=2; g_pp.MultiSampleType=D3DMULTISAMPLE_NONE;
    g_pp.SwapEffect=D3DSWAPEFFECT_DISCARD;
    g_pp.EnableAutoDepthStencil=TRUE;
    g_pp.AutoDepthStencilFormat=D3DFMT_D24S8;
    g_pp.PresentationInterval=D3DPRESENT_INTERVAL_ONE;
    HRESULT hr = g_d3d->CreateDevice(D3DADAPTER_DEFAULT,D3DDEVTYPE_HAL,NULL,
        D3DCREATE_HARDWARE_VERTEXPROCESSING,&g_pp,&g_device);
    if (FAILED(hr)) return false;

    // Xbox 360 D3D9 uses programmable shaders, not desktop fixed-function transforms.
    ID3DXBuffer* shaderCode = NULL;
    ID3DXBuffer* shaderErrors = NULL;
    hr = D3DXCompileShader(g_vertexShaderSource, (UINT)strlen(g_vertexShaderSource),
        NULL, NULL, "main", "vs_2_0", 0, &shaderCode, &shaderErrors, NULL);
    if (FAILED(hr)) {
        if (shaderErrors) {
            OutputDebugStringA((const char*)shaderErrors->GetBufferPointer());
            shaderErrors->Release();
        }
        return false;
    }
    hr = g_device->CreateVertexShader((const DWORD*)shaderCode->GetBufferPointer(), &g_vertexShader);
    shaderCode->Release();
    if (shaderErrors) shaderErrors->Release();
    if (FAILED(hr)) return false;

    static const char* pixelShaderSource =
        "float4 main(float4 color : COLOR0) : COLOR0 { return color; }";
    shaderCode = NULL;
    shaderErrors = NULL;
    hr = D3DXCompileShader(pixelShaderSource, (UINT)strlen(pixelShaderSource),
        NULL, NULL, "main", "ps_2_0", 0, &shaderCode, &shaderErrors, NULL);
    if (FAILED(hr)) {
        if (shaderErrors) {
            OutputDebugStringA((const char*)shaderErrors->GetBufferPointer());
            shaderErrors->Release();
        }
        return false;
    }
    hr = g_device->CreatePixelShader((const DWORD*)shaderCode->GetBufferPointer(), &g_pixelShader);
    shaderCode->Release();
    if (shaderErrors) shaderErrors->Release();
    if (FAILED(hr)) return false;

    static const D3DVERTEXELEMENT9 elements[] = {
        { 0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0 },
        { 0, 12, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_COLOR, 0 },
        D3DDECL_END()
    };
    hr = g_device->CreateVertexDeclaration(elements, &g_vertexDecl);
    if (FAILED(hr)) return false;
    return true;
}
void __cdecl main() {
    srand((unsigned int)GetTickCount());
    if (!InitD3D()) return;
    ResetGame();
    DWORD previous=GetTickCount();
    for (;;) {
        DWORD current=GetTickCount();
        float dt=(current-previous)/1000.0f;
        previous=current;
        dt=Clamp(dt,0.001f,0.05f);
        Update(dt);
        Render();
    }
}
