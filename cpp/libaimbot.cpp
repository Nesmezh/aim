// libaimbot.cpp — Standoff 2 aimbot + ESP + ImGui Menu (ARM64)
#include <android/log.h>
#include <android/input.h>
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#include <math.h>
#include <string.h>
#include <stdint.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <sys/mman.h>
#include <mutex>

#include "imgui.h"
#include "imgui_impl_opengl3.h"

#define LOG_TAG "zeroaim"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO,  LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

#if defined(__LP64__)
  #define OBJ_DATA_OFF   16
  #define ARRAY_DATA_OFF 32
  #define ARRAY_LEN_OFF  24
#else
  #define OBJ_DATA_OFF   8
  #define ARRAY_DATA_OFF 16
  #define ARRAY_LEN_OFF  12
#endif

// FILL: имена классов
static const char *NS_EMPTY             = "";
static const char *CLASS_PLAYER         = "Assets.Scripts.Game.Player";
static const char *CLASS_MATCH          = "Assets.Scripts.Game.Match";
static const char *CLASS_CAMERA_NS      = "UnityEngine";
static const char *CLASS_CAMERA         = "Camera";
static const char *CLASS_TRANSFORM_NS   = "UnityEngine";
static const char *CLASS_TRANSFORM      = "Transform";

static const char *METHOD_LOCAL         = "get_LocalPlayer";
static const char *METHOD_ALL           = "get_AllPlayers";
static const char *METHOD_POS           = "get_Position";
static const char *METHOD_HEAD          = "get_HeadPosition";
static const char *METHOD_TEAM          = "get_TeamId";
static const char *METHOD_HEALTH        = "get_Health";
static const char *METHOD_CAM_MAIN      = "get_main";
static const char *METHOD_GET_TRANSFORM = "get_transform";
static const char *METHOD_GET_POS_T     = "get_position";
static const char *METHOD_GET_ROT_T     = "get_rotation";
static const char *METHOD_SET_ROT_T     = "set_rotation";
static const char *METHOD_MATCH_INST    = "get_Instance";
static const char *FIELD_MATCH_INST     = "instance";
static const char *METHOD_W2S           = "WorldToScreenPoint";

typedef void*  (*fn_domain_get)();
typedef void** (*fn_domain_get_assemblies)(void*, size_t*);
typedef void*  (*fn_assembly_get_image)(void*);
typedef void*  (*fn_class_from_name)(void*, const char*, const char*);
typedef void*  (*fn_class_get_method_from_name)(void*, const char*, int);
typedef void*  (*fn_runtime_invoke)(void*, void*, void**, void**);
typedef void*  (*fn_class_get_field_from_name)(void*, const char*);
typedef void   (*fn_field_get_value)(void*, void*, void*);

static fn_domain_get                 p_domain_get;
static fn_domain_get_assemblies      p_domain_get_assemblies;
static fn_assembly_get_image         p_assembly_get_image;
static fn_class_from_name            p_class_from_name;
static fn_class_get_method_from_name p_class_get_method_from_name;
static fn_runtime_invoke             p_runtime_invoke;
static fn_class_get_field_from_name  p_class_get_field_from_name;
static fn_field_get_value            p_field_get_value;

struct Config {
    bool  enabled      = true;
    bool  esp          = true;
    float fov          = 180.0f;
    float smooth       = 1.0f;
    float max_distance = 400.0f;
    bool  head         = true;
} cfg;

struct Vec3 { float x, y, z; };
struct Quat { float x, y, z, w; };

static inline Vec3 vsub(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
static inline float vdot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
static inline float vlen(Vec3 a) { return sqrtf(vdot(a,a)); }
static inline Vec3 vnorm(Vec3 a) {
    float l = vlen(a);
    if (l < 1e-6f) return {0,0,1};
    return {a.x/l, a.y/l, a.z/l};
}

static Quat quat_from_forward(Vec3 fwd) {
    fwd = vnorm(fwd);
    Vec3 up = {0,1,0};
    if (fabsf(fwd.y) > 0.99f) up = {0,0,1};
    Vec3 right = vnorm({ up.y*fwd.z - up.z*fwd.y, up.z*fwd.x - up.x*fwd.z, up.x*fwd.y - up.y*fwd.x });
    up = { fwd.y*right.z - fwd.z*right.y, fwd.z*right.x - fwd.x*right.z, fwd.x*right.y - fwd.y*right.x };
    float m00=right.x,m01=up.x,m02=fwd.x;
    float m10=right.y,m11=up.y,m12=fwd.y;
    float m20=right.z,m21=up.z,m22=fwd.z;
    float tr = m00+m11+m22;
    Quat q;
    if (tr > 0) {
        float s = sqrtf(tr+1.0f)*2.0f;
        q.w = 0.25f*s; q.x = (m21-m12)/s; q.y = (m02-m20)/s; q.z = (m10-m01)/s;
    } else if (m00 > m11 && m00 > m22) {
        float s = sqrtf(1.0f+m00-m11-m22)*2.0f;
        q.w = (m21-m12)/s; q.x = 0.25f*s; q.y = (m01+m10)/s; q.z = (m02+m20)/s;
    } else if (m11 > m22) {
        float s = sqrtf(1.0f+m11-m00-m22)*2.0f;
        q.w = (m02-m20)/s; q.x = (m01+m10)/s; q.y = 0.25f*s; q.z = (m12+m21)/s;
    } else {
        float s = sqrtf(1.0f+m22-m00-m11)*2.0f;
        q.w = (m10-m01)/s; q.x = (m02+m20)/s; q.y = (m12+m21)/s; q.z = 0.25f*s;
    }
    return q;
}

static Quat quat_slerp(Quat a, Quat b, float t) {
    float d = a.x*b.x + a.y*b.y + a.z*b.z + a.w*b.w;
    if (d < 0) { b.x=-b.x; b.y=-b.y; b.z=-b.z; b.w=-b.w; d=-d; }
    if (d > 0.9995f) {
        Quat r = { a.x+(b.x-a.x)*t, a.y+(b.y-a.y)*t, a.z+(b.z-a.z)*t, a.w+(b.w-a.w)*t };
        float l = sqrtf(r.x*r.x + r.y*r.y + r.z*r.z + r.w*r.w);
        return {r.x/l, r.y/l, r.z/l, r.w/l};
    }
    float th0 = acosf(d), th = th0 * t;
    float s0 = sinf(th0 - th) / sinf(th0);
    float s1 = sinf(th) / sinf(th0);
    return { a.x*s0 + b.x*s1, a.y*s0 + b.y*s1, a.z*s0 + b.z*s1, a.w*s0 + b.w*s1 };
}

static inline void* invoke(void* m, void* o, void** a) {
    void* e = nullptr;
    return p_runtime_invoke(m, o, a, &e);
}
static inline int32_t box_i32(void* b) { return b ? *(int32_t*)((char*)b + OBJ_DATA_OFF) : 0; }
static inline Vec3    box_v3 (void* b) { return b ? *(Vec3*)((char*)b + OBJ_DATA_OFF)    : Vec3{0,0,0}; }
static inline void*   arr_at (void* a, int32_t i) { return *(void**)((char*)a + ARRAY_DATA_OFF + (size_t)i * sizeof(void*)); }
static inline int32_t arr_len(void* a) { return *(int32_t*)((char*)a + ARRAY_LEN_OFF); }

static void* list_items(void* list) {
    if (!list) return nullptr;
    void* k = *(void**)list;
    void* f = p_class_get_field_from_name(k, "_items");
    if (!f) return nullptr;
    void* out = nullptr;
    p_field_get_value(list, f, &out);
    return out;
}
static int32_t list_size(void* list) {
    if (!list) return 0;
    void* k = *(void**)list;
    void* f = p_class_get_field_from_name(k, "_size");
    if (!f) return 0;
    int32_t n = 0;
    p_field_get_value(list, f, &n);
    return n;
}

static void* kPlayer     = nullptr;
static void* kMatch      = nullptr;
static void* kCamera     = nullptr;
static void* kTransform  = nullptr;

static void* m_getLocal     = nullptr;
static void* m_getAll       = nullptr;
static void* m_getPos       = nullptr;
static void* m_getHead      = nullptr;
static void* m_getTeam      = nullptr;
static void* m_getHealth    = nullptr;
static void* m_getMainCam   = nullptr;
static void* m_getTransform = nullptr;
static void* m_getRot       = nullptr;
static void* m_setRot       = nullptr;
static void* m_getPosT      = nullptr;
static void* m_w2s          = nullptr;
static void* s_matchInstance = nullptr;

static bool init_classes() {
    if (kPlayer && m_getPos && m_getAll) return true;

    void* domain = p_domain_get();
    size_t n = 0;
    void** asms = p_domain_get_assemblies(domain, &n);
    void* image = nullptr;
    for (size_t i = 0; i < n; i++) {
        void* img = p_assembly_get_image(asms[i]);
        if (p_class_from_name(img, NS_EMPTY, CLASS_PLAYER)) { image = img; break; }
    }
    if (!image) { LOGE("game image not found"); return false; }

    kPlayer     = p_class_from_name(image, NS_EMPTY,         CLASS_PLAYER);
    kMatch      = p_class_from_name(image, NS_EMPTY,         CLASS_MATCH);
    kCamera     = p_class_from_name(image, CLASS_CAMERA_NS,  CLASS_CAMERA);
    kTransform  = p_class_from_name(image, CLASS_TRANSFORM_NS, CLASS_TRANSFORM);

    if (kMatch) {
        m_getLocal = p_class_get_method_from_name(kMatch, METHOD_LOCAL, 0);
        m_getAll   = p_class_get_method_from_name(kMatch, METHOD_ALL,   0);
        void* inst_field = p_class_get_field_from_name(kMatch, FIELD_MATCH_INST);
        if (inst_field) {
            void* inst = nullptr;
            p_field_get_value(nullptr, inst_field, &inst);
            s_matchInstance = inst;
        }
    }
    if (kPlayer) {
        m_getPos    = p_class_get_method_from_name(kPlayer, METHOD_POS,    0);
        m_getHead   = p_class_get_method_from_name(kPlayer, METHOD_HEAD,   0);
        m_getTeam   = p_class_get_method_from_name(kPlayer, METHOD_TEAM,   0);
        m_getHealth = p_class_get_method_from_name(kPlayer, METHOD_HEALTH, 0);
    }
    if (kCamera) {
        m_getMainCam   = p_class_get_method_from_name(kCamera, METHOD_CAM_MAIN,      0);
        m_getTransform = p_class_get_method_from_name(kCamera, METHOD_GET_TRANSFORM, 0);
        m_w2s          = p_class_get_method_from_name(kCamera, METHOD_W2S,           1);
    }
    if (kTransform) {
        m_getPosT = p_class_get_method_from_name(kTransform, METHOD_GET_POS_T, 0);
        m_getRot  = p_class_get_method_from_name(kTransform, METHOD_GET_ROT_T, 0);
        m_setRot  = p_class_get_method_from_name(kTransform, METHOD_SET_ROT_T, 1);
    }
    if (!kPlayer || !m_getAll) { LOGE("core classes missing"); return false; }
    LOGI("il2cpp classes resolved");
    return true;
}

// --- ESP DATA ---
struct EspData { ImVec2 head; ImVec2 feet; int health; };
static EspData g_esp[64];
static int g_esp_count = 0;
static std::mutex g_esp_mutex;

struct Target { void* p; float score; Vec3 head; };

static void aim_once() {
    if (!init_classes()) return;

    void* match = s_matchInstance;
    if (!match && kMatch) {
        void* mi = p_class_get_method_from_name(kMatch, METHOD_MATCH_INST, 0);
        if (mi) match = invoke(mi, nullptr, nullptr);
    }
    if (!match) return;

    void* local = invoke(m_getLocal, match, nullptr);
    if (!local) return;

    Vec3 my_pos  = box_v3(invoke(m_getPos,  local, nullptr));
    int  my_team = box_i32(invoke(m_getTeam, local, nullptr));

    void* cam = invoke(m_getMainCam, nullptr, nullptr);
    if (!cam) return;
    void* cam_tr = invoke(m_getTransform, cam, nullptr);
    if (!cam_tr) return;
    Vec3 cam_pos = box_v3(invoke(m_getPosT, cam_tr, nullptr));

    // Направление взгляда из кватерниона поворота камеры.
    Vec3 cam_fwd = { 0, 0, 1 };
    {
        void* rot_box = invoke(m_getRot, cam_tr, nullptr);
        if (rot_box) {
            Quat q = *(Quat*)((char*)rot_box + OBJ_DATA_OFF);
            // rotate (0,0,1) by q
            Vec3 f = {
                2.0f*(q.x*q.z + q.w*q.y),
                2.0f*(q.y*q.z - q.w*q.x),
                1.0f - 2.0f*(q.x*q.x + q.y*q.y)
            };
            cam_fwd = vnorm(f);
        }
    }

    void* all = invoke(m_getAll, match, nullptr);
    if (!all) return;

    void* items = list_items(all);
    int32_t n = 0;
    if (items) n = list_size(all);
    else { items = all; n = arr_len(all); }

    Target best {nullptr, 1e30f, {0,0,0}};

    g_esp_mutex.lock();
    g_esp_count = 0;

    extern int imgui_h;

    for (int32_t i = 0; i < n; i++) {
        void* pl = arr_at(items, i);
        if (!pl || pl == local) continue;
        int hp = box_i32(invoke(m_getHealth, pl, nullptr));
        if (hp <= 0) continue;
        if (box_i32(invoke(m_getTeam, pl, nullptr)) == my_team) continue;

        Vec3 tp_head = box_v3(invoke(m_getHead, pl, nullptr));
        Vec3 tp_feet = box_v3(invoke(m_getPos,  pl, nullptr));
        float d = vlen(vsub(tp_head, my_pos));

        // ESP W2S
        if (cfg.esp && m_w2s && imgui_h > 0) {
            void* p_head[] = { &tp_head };
            Vec3 sh = box_v3(invoke(m_w2s, cam, p_head));

            void* p_feet[] = { &tp_feet };
            Vec3 sf = box_v3(invoke(m_w2s, cam, p_feet));

            if (sh.z > 0.1f && sf.z > 0.1f) {
                if (g_esp_count < 64) {
                    g_esp[g_esp_count].head = ImVec2(sh.x, imgui_h - sh.y);
                    g_esp[g_esp_count].feet = ImVec2(sf.x, imgui_h - sf.y);
                    g_esp[g_esp_count].health = hp;
                    g_esp_count++;
                }
            }
        }

        // AIMBOT logic
        if (!cfg.enabled) continue;
        if (d > cfg.max_distance) continue;

        Vec3 to  = vnorm(vsub(tp_head, cam_pos));
        float dot = vdot(to, cam_fwd);
        if (dot < -1.0f) dot = -1.0f;
        if (dot >  1.0f) dot =  1.0f;
        float ang = acosf(dot) * 57.29578f;
        if (ang > cfg.fov) continue;

        float score = d + ang * 2.0f;
        if (score < best.score) { best.p = pl; best.score = score; best.head = tp_head; }
    }
    g_esp_mutex.unlock();

    if (!cfg.enabled || !best.p) return;

    Vec3 dir  = vnorm(vsub(best.head, cam_pos));
    Quat want = quat_from_forward(dir);

    void* cur_box = invoke(m_getRot, cam_tr, nullptr);
    Quat cur = cur_box ? *(Quat*)((char*)cur_box + OBJ_DATA_OFF) : want;
    Quat out = (cfg.smooth <= 1.0f) ? want : quat_slerp(cur, want, 1.0f / cfg.smooth);

    void* params[] = { &out };
    invoke(m_setRot, cam_tr, params);
}

// ============================================================
// INLINE HOOK (ARM64)
// ldr x17, #8 ; br x17 ; .quad <addr>  = 16 байт
// ============================================================
static void* hook_function(void* target, void* hook) {
    if (!target || !hook) return nullptr;

    uintptr_t page_size = sysconf(_SC_PAGESIZE);
    uintptr_t start = (uintptr_t)target & ~(page_size - 1);
    size_t len = ((uintptr_t)target + 16) - start;
    len = (len + page_size - 1) & ~(page_size - 1);
    mprotect((void*)start, len, PROT_READ | PROT_WRITE | PROT_EXEC);

    uint8_t* tramp = (uint8_t*)mmap(nullptr, 4096,
        PROT_READ | PROT_WRITE | PROT_EXEC,
        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memcpy(tramp, target, 16);

    // ldr x17, #8 ; br x17 ; .quad <return addr>
    uint8_t jump_back[16] = {0x51,0x00,0x00,0x58, 0x20,0x02,0x1F,0xD6};
    void* ret_addr = (uint8_t*)target + 16;
    memcpy(jump_back + 8, &ret_addr, 8);
    memcpy(tramp + 16, jump_back, 16);

    // ldr x17, #8 ; br x17 ; .quad <hook>
    uint8_t patch[16] = {0x51,0x00,0x00,0x58, 0x20,0x02,0x1F,0xD6};
    memcpy(patch + 8, &hook, 8);

    memcpy(target, patch, 16);
    __builtin___clear_cache((char*)target, (char*)target + 16);
    return tramp;
}

// ============================================================
// IMGUI OVERLAY
// ============================================================
int imgui_h = 0;
int imgui_w = 0;
static bool imgui_init = false;

typedef EGLBoolean (*eglSwapBuffers_t)(EGLDisplay dpy, EGLSurface surf);
static eglSwapBuffers_t orig_eglSwapBuffers = nullptr;

static EGLBoolean hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surf) {
    if (!imgui_init) {
        eglQuerySurface(dpy, surf, EGL_WIDTH, &imgui_w);
        eglQuerySurface(dpy, surf, EGL_HEIGHT, &imgui_h);
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(imgui_w, imgui_h);
        ImGui_ImplOpenGL3_Init("#version 300 es");
        imgui_init = true;
    }

    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();

    // Draw Menu
    ImGui::SetNextWindowSize(ImVec2(250, 180), ImGuiCond_FirstUseEver);
    ImGui::Begin("ZeroAim Menu", nullptr, ImGuiWindowFlags_NoCollapse);
    ImGui::Checkbox("Enable Aimbot", &cfg.enabled);
    ImGui::Checkbox("Enable ESP", &cfg.esp);
    ImGui::Checkbox("Aim at Head", &cfg.head);
    ImGui::SliderFloat("FOV", &cfg.fov, 0.0f, 180.0f, "%.0f");
    ImGui::SliderFloat("Smooth", &cfg.smooth, 1.0f, 10.0f, "%.1f");
    ImGui::End();

    // Draw ESP
    if (cfg.esp) {
        g_esp_mutex.lock();
        ImDrawList* draw = ImGui::GetBackgroundDrawList();
        for (int i = 0; i < g_esp_count; i++) {
            float h = g_esp[i].feet.y - g_esp[i].head.y;
            float w = h * 0.5f;
            if (h > 5.0f) {
                ImU32 color = IM_COL32(0, 255, 0, 255);
                draw->AddRect(ImVec2(g_esp[i].head.x - w/2, g_esp[i].head.y),
                              ImVec2(g_esp[i].head.x + w/2, g_esp[i].feet.y), color, 0, 0, 1.5f);
            }
        }
        g_esp_mutex.unlock();
    }

    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

    return orig_eglSwapBuffers(dpy, surf);
}

typedef int32_t (*AMotionEvent_getAction_t)(const AInputEvent* ev);
static AMotionEvent_getAction_t orig_getAction = nullptr;
static int32_t hook_getAction(const AInputEvent* ev) {
    int32_t action = orig_getAction(ev);
    if (!imgui_init) return action;

    int masked = action & AMOTION_EVENT_ACTION_MASK;
    if (masked == AMOTION_EVENT_ACTION_DOWN || masked == AMOTION_EVENT_ACTION_MOVE || masked == AMOTION_EVENT_ACTION_UP) {
        float x = AMotionEvent_getX(ev, 0);
        float y = AMotionEvent_getY(ev, 0);

        ImGuiIO& io = ImGui::GetIO();
        if (masked == AMOTION_EVENT_ACTION_DOWN) { io.MousePos = ImVec2(x, y); io.MouseDown[0] = true; }
        else if (masked == AMOTION_EVENT_ACTION_UP) { io.MouseDown[0] = false; }
        else if (masked == AMOTION_EVENT_ACTION_MOVE) { io.MousePos = ImVec2(x, y); }
    }
    return action;
}

static void* aim_thread(void*) {
    void* handle = nullptr;
    for (int i = 0; i < 120 && !handle; i++) {
        handle = dlopen("libil2cpp.so", RTLD_NOW);
        if (!handle) usleep(500000);
    }
    if (!handle) return nullptr;

    #define R(name) p_##name = (fn_##name)dlsym(handle, "il2cpp_" #name); \
        if (!p_##name) { LOGE("missing il2cpp_" #name); return nullptr; }
    R(domain_get) R(domain_get_assemblies) R(assembly_get_image)
    R(class_from_name) R(class_get_method_from_name) R(runtime_invoke)
    R(class_get_field_from_name) R(field_get_value)
    #undef R

    // Custom Hooks (ARM64)
    void* egl = dlopen("libEGL.so", RTLD_LAZY);
    if (egl) orig_eglSwapBuffers = (eglSwapBuffers_t)hook_function(dlsym(egl, "eglSwapBuffers"), (void*)hook_eglSwapBuffers);

    void* andr = dlopen("libandroid.so", RTLD_LAZY);
    if (andr) orig_getAction = (AMotionEvent_getAction_t)hook_function(dlsym(andr, "AMotionEvent_getAction"), (void*)hook_getAction);

    sleep(12);

    while (true) {
        aim_once();
        usleep(8000);
    }
    return nullptr;
}

extern "C" __attribute__((constructor))
void lib_entry() {
    LOGI("libaimbot constructed in pid %d", getpid());
    pthread_t t;
    pthread_create(&t, nullptr, aim_thread, nullptr);
    pthread_detach(t);
}
