// Runs the engine's own NAV loading code, cut out of the SDK by extract.py, against a small stub layer for the
// parts of the game it touches (buffer, containers, mesh bookkeeping). Usage: engine_reader <base|tf|cs> <file.nav>
// Prints one line: result code, counts, unread bytes and the checksum of nav_hash.h.
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <map>
#include <string>
#include <vector>
#include "nav_hash.h"

// ---------------------------------------------------------------- stubs: base types
typedef unsigned char byte;
#define Assert(...) ((void)0)
#define AssertMsg(...) ((void)0)
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MDLCACHE_CRITICAL_SECTION()
#define FOR_EACH_VEC(v, it) for (int it = 0; it < (v).Count(); ++it)
#define MAX_PATH 260
#define Q_snprintf snprintf
#define STRING(x) (x)
#define HalfHumanHeight 35.5f
#define NAV_MAGIC_NUMBER 0xFEEDFACE
#define UNDEFINED_PLACE 0
#define FORMAT_BSPFILE "maps\\%s.bsp"
#define FORMAT_NAVFILE "maps\\%s.nav"
#define MAX_NAV_TEAMS 2
static void Msg(const char *f, ...) { va_list a; va_start(a, f); vfprintf(stderr, f, a); va_end(a); }
#define Warning Msg
#define DevMsg Msg
#define DevWarning Msg
static bool IsX360() { return false; }
typedef unsigned int Place;

struct Vector {
    float x, y, z;
    Vector() : x(0), y(0), z(0) {}
    Vector(float a, float b, float c) : x(a), y(b), z(c) {}
    Vector operator-(const Vector &o) const { return Vector(x - o.x, y - o.y, z - o.z); }
    Vector operator+(const Vector &o) const { return Vector(x + o.x, y + o.y, z + o.z); }
    float Length() const { return sqrtf(x * x + y * y + z * z); }
    void Init(float a = 0, float b = 0, float c = 0) { x = a; y = b; z = c; }
};

enum NavErrorType { NAV_OK, NAV_CANT_ACCESS_FILE, NAV_INVALID_FILE, NAV_BAD_FILE_VERSION, NAV_FILE_OUT_OF_DATE, NAV_CORRUPT_DATA, NAV_OUT_OF_MEMORY };
enum NavCornerType { NORTH_WEST = 0, NORTH_EAST, SOUTH_EAST, SOUTH_WEST, NUM_CORNERS };
static const int NavCurrentVersion = 16;   // nav_file.cpp: the highest version the engine reads
enum NavDirType { NORTH = 0, EAST = 1, SOUTH = 2, WEST = 3, NUM_DIRECTIONS };
enum NavTraverseType { GO_NORTH = 0, GO_EAST, GO_SOUTH, GO_WEST, GO_LADDER_UP, GO_LADDER_DOWN, GO_JUMP, GO_ELEVATOR_UP, GO_ELEVATOR_DOWN };
static NavDirType OppositeDirection(NavDirType d) { return (NavDirType)((d + 2) & 3); }
struct Extent { Vector lo, hi; };

// Reads like CUtlBuffer: a read past the end returns 0, does not advance, and sets a sticky error.
static bool g_buf_valid; static size_t g_buf_unread;
class CUtlBuffer {
public:
    enum { READ_ONLY = 1 };
    CUtlBuffer(int, int, int) : p_(0), size_(0), pos_(0), err_(false) {}
    ~CUtlBuffer() { if (p_) { g_buf_valid = !err_; g_buf_unread = size_ - pos_; } }
    void Set(const unsigned char *p, size_t n) { p_ = p; size_ = n; }
    bool IsValid() const { return !err_; }
    unsigned char GetUnsignedChar() { return Rd<unsigned char>(); }
    unsigned short GetUnsignedShort() { return Rd<unsigned short>(); }
    unsigned int GetUnsignedInt() { return Rd<unsigned int>(); }
    int GetInt() { return Rd<int>(); }
    float GetFloat() { return Rd<float>(); }
    void Get(void *dst, int n) { if (pos_ + (size_t)n > size_) { err_ = true; return; } memcpy(dst, p_ + pos_, n); pos_ += n; }
private:
    template <class T> T Rd() { T v = 0; if (pos_ + sizeof(T) > size_) { err_ = true; return 0; } memcpy(&v, p_ + pos_, sizeof(T)); pos_ += sizeof(T); return v; }
    const unsigned char *p_; size_t size_, pos_; bool err_;
};

template <class T> class CUtlVector {
public:
    int Count() const { return (int)v.size(); }
    T &operator[](int i) { return v.at(i); }
    const T &operator[](int i) const { return v.at(i); }
    void EnsureCapacity(unsigned n) { v.reserve(n < (1u << 20) ? n : (1u << 20)); }   // a hostile count must not abort the harness
    int AddToTail(const T &x) { v.push_back(x); return (int)v.size() - 1; }
    int AddToTail() { v.push_back(T()); return (int)v.size() - 1; }
    void RemoveAll() { v.clear(); }
    int Find(const T &x) const { for (size_t i = 0; i < v.size(); i++) if (v[i] == x) return (int)i; return -1; }
    static int InvalidIndex() { return -1; }
    bool HasElement(const T &x) const { return Find(x) >= 0; }
    bool FindAndRemove(const T &x) { int i = Find(x); if (i < 0) return false; v.erase(v.begin() + i); return true; }
    void Sort(int (*cmp)(const T *, const T *)) { qsort(v.data(), v.size(), sizeof(T), (int (*)(const void *, const void *))cmp); }
    std::vector<T> v;
};
template <class T, int N> class CUtlVectorFixedGrowable : public CUtlVector<T> {};

// ---------------------------------------------------------------- stubs: navigation classes
class CNavArea; class CNavLadder; class HidingSpot;
struct NavConnect {
    NavConnect() : area(0), length(-1) {}
    union { unsigned int id; CNavArea *area; };
    mutable float length;
    bool operator==(const NavConnect &o) const { return area == o.area; }
};
union NavLadderConnect {
    NavLadderConnect() : ladder(0) {}
    unsigned int id; CNavLadder *ladder;
    bool operator==(const NavLadderConnect &o) const { return ladder == o.ladder; }
};
struct AreaBindInfo {
    AreaBindInfo() : area(0), attributes(0) {}
    union { CNavArea *area; unsigned int id; };
    unsigned char attributes;
    bool operator==(const AreaBindInfo &o) const { return area == o.area; }
};
struct SpotOrder { float t; union { HidingSpot *spot; unsigned int id; }; SpotOrder() : t(0), spot(0) {} };
struct Ray { Vector from, to; };
struct SpotEncounter { NavConnect from; NavDirType fromDir; NavConnect to; NavDirType toDir; Ray path; CUtlVector<SpotOrder> spots; };
typedef CUtlVector<NavConnect> NavConnectVector;
typedef CUtlVector<NavLadderConnect> NavLadderConnectVector;
typedef CUtlVector<AreaBindInfo> CAreaBindInfoArray;

class HidingSpot;
static CUtlVector<HidingSpot *> TheHidingSpots;
class HidingSpot {
public:
    enum { IN_COVER = 0x01 };
    HidingSpot() : m_pos(), m_id(m_nextID++), m_flags(0), m_area(0) { TheHidingSpots.AddToTail(this); }
    void SetPosition(const Vector &p) { m_pos = p; }
    void SetFlags(int f) { m_flags = (unsigned char)f; }
    unsigned int GetID() const { return m_id; }
    void Load(class CUtlBuffer &b, unsigned int version);
    NavErrorType PostLoad(void);
    Vector m_pos; unsigned int m_id; unsigned char m_flags; CNavArea *m_area;
    static unsigned int m_nextID;
};
unsigned int HidingSpot::m_nextID = 1;
static HidingSpot *GetHidingSpotByID(unsigned int id)
{ for (int i = 0; i < TheHidingSpots.Count(); i++) if (TheHidingSpots[i]->GetID() == id) return TheHidingSpots[i]; return 0; }

class CNavLadder {
public:
    enum { LADDER_UP = 0, LADDER_DOWN, NUM_LADDER_DIRECTIONS };
    void Load(CUtlBuffer &b, unsigned int version);
    void SetDir(NavDirType d) { m_dir = d; }
    void FindLadderEntity() {}
    unsigned int m_id; float m_width, m_length; Vector m_top, m_bottom; NavDirType m_dir;
    CNavArea *m_topForwardArea, *m_topLeftArea, *m_topRightArea, *m_topBehindArea, *m_bottomArea;
    static unsigned int m_nextID;
    CNavLadder() : m_id(0), m_width(0), m_length(0), m_dir(NORTH), m_topForwardArea(0), m_topLeftArea(0), m_topRightArea(0), m_topBehindArea(0), m_bottomArea(0) {}
};
unsigned int CNavLadder::m_nextID = 1;

class CNavMesh;
static CNavMesh *TheNavMesh;
static CUtlVector<CNavArea *> TheNavAreas;

class CNavArea {
public:
    CNavArea() : m_id(0), m_attributeFlags(0), m_neZ(0), m_swZ(0), m_invDxCorners(0), m_invDyCorners(0), m_place(0), m_inheritVisibilityFrom() { m_earliestOccupyTime[0] = m_earliestOccupyTime[1] = 0; for (int i = 0; i < 4; i++) m_lightIntensity[i] = 0; }
    virtual ~CNavArea() {}
    virtual NavErrorType Load(CUtlBuffer &b, unsigned int version, unsigned int subVersion);
    virtual NavErrorType PostLoad(void);
    void CheckWaterLevel() {}
    void ComputePortal(const CNavArea *, NavDirType, Vector *p, float *w) const { *p = m_center; *w = 0; }
    float GetZ(const Vector &) const { return m_neZ; }
    const Vector &GetCenter() const { return m_center; }
    unsigned int GetID() const { return m_id; }
    void GetExtent(Extent *e) const { e->lo = m_nwCorner; e->hi = m_seCorner; }
    void SetPlace(Place p) { m_place = p; }
    Place GetPlace() const { return m_place; }
    const NavConnectVector *GetAdjacentAreas(NavDirType d) const { return &m_connect[d]; }
    void AddIncomingConnection(CNavArea *, NavDirType) {}
    void ClearAllNavCostEntities() {}
    void ComputeEarliestOccupyTimes() {}
    unsigned int m_id; int m_attributeFlags;
    Vector m_nwCorner, m_seCorner, m_center; float m_neZ, m_swZ, m_invDxCorners, m_invDyCorners;
    NavConnectVector m_connect[NUM_DIRECTIONS];
    CUtlVector<HidingSpot *> m_hidingSpots;
    CUtlVector<SpotEncounter *> m_spotEncounters;
    Place m_place;
    NavLadderConnectVector m_ladder[CNavLadder::NUM_LADDER_DIRECTIONS];
    float m_earliestOccupyTime[MAX_NAV_TEAMS], m_lightIntensity[NUM_CORNERS];
    CAreaBindInfoArray m_potentiallyVisibleAreas;
    AreaBindInfo m_inheritVisibilityFrom;
    static unsigned int m_nextID;
};
unsigned int CNavArea::m_nextID = 1;

class CTFNavArea : public CNavArea { public: NavErrorType Load(CUtlBuffer &b, unsigned int version, unsigned int subVersion); };
class CCSNavArea : public CNavArea {
public:
    struct Approach { NavConnect here, prev, next; NavTraverseType prevToHereHow, hereToNextHow; };
    CCSNavArea() : m_approachCount(0) {}
    NavErrorType Load(CUtlBuffer &b, unsigned int version, unsigned int subVersion);
    NavErrorType LoadLegacy(CUtlBuffer &, unsigned int, unsigned int) { return NAV_INVALID_FILE; }   // only versions below 15
    enum { MAX_APPROACH_AREAS = 16 };
    unsigned char m_approachCount; Approach m_approach[MAX_APPROACH_AREAS];
};

class PlaceDirectory {
public:
    typedef unsigned short IndexType;
    PlaceDirectory();
    void Reset(void);
    bool IsKnown(Place place) const;
    IndexType GetIndex(Place place) const;
    void AddPlace(Place place);
    Place IndexToPlace(IndexType entry) const;
    void Load(CUtlBuffer &fileBuffer, int version);
    bool HasUnnamedPlaces() const { return m_hasUnnamedAreas; }
    CUtlVector<Place> m_directory; bool m_hasUnnamedAreas;
};
static PlaceDirectory placeDirectory;

enum Mode { MODE_BASE, MODE_TF, MODE_CS };
static Mode g_mode = MODE_BASE;
static std::vector<std::string> g_place_names;
static unsigned int g_version, g_subversion;
static const unsigned char *g_file; static size_t g_file_size;

struct Obstacle { void OnNavMeshLoaded() {} };
struct NavFileSystem { unsigned int Size(const char *) { return 0; } } static g_fs, *filesystem = &g_fs;
struct EngineStub { bool IsDedicatedServer() { return true; } } static g_engine, *engine = &g_engine;
struct GlobalVars { const char *mapname; } static g_globals = { "test" }, *gpGlobals = &g_globals;
struct GameRulesStub { void OnNavMeshLoad() {} } static g_rules; static GameRulesStub *GameRules() { return &g_rules; }
struct CNavVectorNoEditAllocator { static void Reset() {} };

class CNavMesh {
public:
    CNavMesh() : m_isAnalyzed(false), m_isOutOfDate(false), m_isLoaded(false) {}
    virtual ~CNavMesh() {}
    virtual unsigned int GetSubVersionNumber() const { return g_mode == MODE_TF ? 2 : g_mode == MODE_CS ? 1 : 0; }
    virtual CNavArea *CreateArea() { if (g_mode == MODE_TF) return new CTFNavArea; if (g_mode == MODE_CS) return new CCSNavArea; return new CNavArea; }
    HidingSpot *CreateHidingSpot() { return new HidingSpot; }
    void Reset() { TheNavAreas.RemoveAll(); m_ladders.RemoveAll(); areas_by_id.clear(); }
    void PreLoadAreas(int) {}
    void AllocateGrid(float, float, float, float) {}
    void AddNavArea(CNavArea *a) { areas_by_id[a->GetID()] = a; }
    void MarkStairAreas() {}
    void BuildLadders() {}
    void LoadCustomDataPreArea(CUtlBuffer &, unsigned int) {}
    void LoadCustomData(CUtlBuffer &, unsigned int sub) { g_subversion = sub; }
    void WarnIfMeshNeedsAnalysis(int v) { g_version = v; }
    void ComputeBattlefrontAreas() {}
    void ValidateNavAreaConnections() {}
    CNavArea *GetNavAreaByID(unsigned int id) const { std::map<unsigned, CNavArea *>::const_iterator i = areas_by_id.find(id); return id && i != areas_by_id.end() ? i->second : 0; }
    CNavArea *GetNavArea(const Vector &p) const { for (int i = 0; i < TheNavAreas.Count(); i++) { CNavArea *a = TheNavAreas[i]; if (p.x >= a->m_nwCorner.x && p.x <= a->m_seCorner.x && p.y >= a->m_nwCorner.y && p.y <= a->m_seCorner.y) return a; } return 0; }
    CNavLadder *GetLadderByID(unsigned int id) const { for (int i = 0; i < m_ladders.Count(); i++) if (m_ladders[i]->m_id == id) return m_ladders[i]; return 0; }
    CUtlVector<CNavLadder *> &GetLadders() { return m_ladders; }
    Place NameToPlace(const char *name) const {
        for (size_t i = 0; i < g_place_names.size(); i++) if (g_place_names[i] == name) return (Place)(i + 1);
        g_place_names.push_back(name); return (Place)g_place_names.size();
    }
    const char *PlaceToName(Place p) const { return p ? g_place_names[p - 1].c_str() : ""; }
    NavErrorType GetNavDataFromFile(CUtlBuffer &out, bool *fromBsp = 0) { out.Set(g_file, g_file_size); if (fromBsp) *fromBsp = false; return NAV_OK; }
    NavErrorType Load(void);
    NavErrorType PostLoad(unsigned int version);
    bool m_isAnalyzed, m_isOutOfDate, m_isLoaded;
    CUtlVector<CNavLadder *> m_ladders;
    CUtlVector<Obstacle *> m_avoidanceObstacles;
    std::map<unsigned, CNavArea *> areas_by_id;
};

// ---------------------------------------------------------------- the engine's own code
#include "extracted.inc"

// ---------------------------------------------------------------- report
static void put_name(nav_hash *h, const char *s) { nav_hash_u32(h, (uint32_t)strlen(s)); for (; *s; s++) nav_hash_u32(h, (uint8_t)*s); }

int main(int argc, char **argv)
{
    if (argc != 3) { fprintf(stderr, "usage: engine_reader <base|tf|cs> <file.nav>\n"); return 2; }
    g_mode = !strcmp(argv[1], "tf") ? MODE_TF : !strcmp(argv[1], "cs") ? MODE_CS : MODE_BASE;
    FILE *f = fopen(argv[2], "rb");
    if (!f) { printf("result=CANT_OPEN\n"); return 2; }
    std::vector<unsigned char> data;
    unsigned char tmp[65536]; size_t n;
    while ((n = fread(tmp, 1, sizeof tmp, f)) > 0) data.insert(data.end(), tmp, tmp + n);
    fclose(f);
    g_file = data.data(); g_file_size = data.size();
    TheNavMesh = new CNavMesh;
    static const char *names[] = { "OK", "CANT_ACCESS_FILE", "INVALID_FILE", "BAD_FILE_VERSION", "FILE_OUT_OF_DATE", "CORRUPT_DATA", "OUT_OF_MEMORY" };
    NavErrorType e = TheNavMesh->Load();

    nav_hash h; nav_hash_init(&h);
    uint32_t hiding = 0, conns = 0;
    nav_hash_u32(&h, g_version); nav_hash_u32(&h, g_subversion); nav_hash_u32(&h, TheNavMesh->m_isAnalyzed);
    nav_hash_u32(&h, (uint32_t)placeDirectory.m_directory.Count());
    for (int i = 0; i < placeDirectory.m_directory.Count(); i++) put_name(&h, TheNavMesh->PlaceToName(placeDirectory.m_directory[i]));
    nav_hash_u32(&h, placeDirectory.HasUnnamedPlaces());
    nav_hash_u32(&h, (uint32_t)TheNavAreas.Count());
    for (int i = 0; i < TheNavAreas.Count(); i++) {
        CNavArea *a = TheNavAreas[i];
        nav_hash_u32(&h, a->m_id); nav_hash_u32(&h, (uint32_t)a->m_attributeFlags);
        nav_hash_f32(&h, a->m_nwCorner.x); nav_hash_f32(&h, a->m_nwCorner.y); nav_hash_f32(&h, a->m_nwCorner.z);
        nav_hash_f32(&h, a->m_seCorner.x); nav_hash_f32(&h, a->m_seCorner.y); nav_hash_f32(&h, a->m_seCorner.z);
        nav_hash_f32(&h, a->m_neZ); nav_hash_f32(&h, a->m_swZ);
        for (int d = 0; d < NUM_DIRECTIONS; d++) {
            nav_hash_u32(&h, (uint32_t)a->m_connect[d].Count()); conns += a->m_connect[d].Count();
            for (int k = 0; k < a->m_connect[d].Count(); k++) nav_hash_u32(&h, a->m_connect[d][k].area ? a->m_connect[d][k].area->m_id : 0);
        }
        nav_hash_u32(&h, (uint32_t)a->m_hidingSpots.Count()); hiding += a->m_hidingSpots.Count();
        for (int k = 0; k < a->m_hidingSpots.Count(); k++) {
            HidingSpot *s = a->m_hidingSpots[k];
            nav_hash_u32(&h, s->m_id); nav_hash_f32(&h, s->m_pos.x); nav_hash_f32(&h, s->m_pos.y); nav_hash_f32(&h, s->m_pos.z); nav_hash_u32(&h, s->m_flags);
        }
        nav_hash_u32(&h, (uint32_t)a->m_spotEncounters.Count());
        for (int k = 0; k < a->m_spotEncounters.Count(); k++) {
            SpotEncounter *s = a->m_spotEncounters[k];
            nav_hash_u32(&h, s->from.area ? s->from.area->m_id : 0); nav_hash_u32(&h, s->fromDir);
            nav_hash_u32(&h, s->to.area ? s->to.area->m_id : 0); nav_hash_u32(&h, s->toDir);
            nav_hash_u32(&h, (uint32_t)s->spots.Count());
            for (int j = 0; j < s->spots.Count(); j++) { nav_hash_u32(&h, s->spots[j].spot ? s->spots[j].spot->m_id : 0); nav_hash_f32(&h, s->spots[j].t); }
        }
        put_name(&h, TheNavMesh->PlaceToName(a->m_place));
        for (int d = 0; d < 2; d++) {
            nav_hash_u32(&h, (uint32_t)a->m_ladder[d].Count());
            for (int k = 0; k < a->m_ladder[d].Count(); k++) nav_hash_u32(&h, a->m_ladder[d][k].ladder ? a->m_ladder[d][k].ladder->m_id : 0);
        }
        nav_hash_f32(&h, a->m_earliestOccupyTime[0]); nav_hash_f32(&h, a->m_earliestOccupyTime[1]);
        for (int c = 0; c < 4; c++) nav_hash_f32(&h, a->m_lightIntensity[c]);
        nav_hash_u32(&h, (uint32_t)a->m_potentiallyVisibleAreas.Count());
        for (int k = 0; k < a->m_potentiallyVisibleAreas.Count(); k++) { nav_hash_u32(&h, a->m_potentiallyVisibleAreas[k].area->m_id); nav_hash_u32(&h, a->m_potentiallyVisibleAreas[k].attributes); }
        nav_hash_u32(&h, a->m_inheritVisibilityFrom.area ? a->m_inheritVisibilityFrom.area->m_id : 0);
        if (g_mode == MODE_CS) {
            CCSNavArea *c = static_cast<CCSNavArea *>(a);
            nav_hash_u32(&h, c->m_approachCount);
            for (int k = 0; k < c->m_approachCount; k++) {
                nav_hash_u32(&h, c->m_approach[k].here.id); nav_hash_u32(&h, c->m_approach[k].prev.id); nav_hash_u32(&h, c->m_approach[k].prevToHereHow);
                nav_hash_u32(&h, c->m_approach[k].next.id); nav_hash_u32(&h, c->m_approach[k].hereToNextHow);
            }
        }
    }
    nav_hash_u32(&h, (uint32_t)TheNavMesh->m_ladders.Count());
    for (int i = 0; i < TheNavMesh->m_ladders.Count(); i++) {
        CNavLadder *l = TheNavMesh->m_ladders[i];
        nav_hash_u32(&h, l->m_id); nav_hash_f32(&h, l->m_width);
        nav_hash_f32(&h, l->m_top.x); nav_hash_f32(&h, l->m_top.y); nav_hash_f32(&h, l->m_top.z);
        nav_hash_f32(&h, l->m_bottom.x); nav_hash_f32(&h, l->m_bottom.y); nav_hash_f32(&h, l->m_bottom.z);
        nav_hash_f32(&h, l->m_length); nav_hash_u32(&h, l->m_dir);
        CNavArea *r[5] = { l->m_topForwardArea, l->m_topLeftArea, l->m_topRightArea, l->m_topBehindArea, l->m_bottomArea };
        for (int k = 0; k < 5; k++) nav_hash_u32(&h, r[k] ? r[k]->m_id : 0);
    }
    printf("result=%s code=%d areas=%d ladders=%d places=%d hiding=%u connections=%u unread=%zu overflow=%d checksum=%016llx\n",
           names[e], (int)e, TheNavAreas.Count(), TheNavMesh->m_ladders.Count(), placeDirectory.m_directory.Count(), hiding, conns,
           g_buf_unread, g_buf_valid ? 0 : 1, (unsigned long long)h.h);
    return e == NAV_OK ? 0 : 1;
}
