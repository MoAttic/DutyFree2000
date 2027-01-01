// SPDX-License-Identifier: GPL-3.0-or-later
/** The private parts of the GS GPU bridge shared by its sources: the target table and the
 *  recorder in r_gs_gpu.cpp, the pure tables in r_gs_gpu_tables.cpp, the native draws in
 *  r_gs_gpu_native.cpp, the kept frame in r_gs_gpu_redraw.cpp and the depth the guest reads in
 *  r_gs_gpu_depth.cpp. Nothing outside code/renderer includes this header. */
#pragma once
#include "r_gs_gpu.h"
#include <array>
#include <atomic>
#include <compare>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace dfs::renderer::bridge {
/** The pixel storage formats of a color target that the bridge tells apart. */
inline constexpr int kPsmCt32 = 0;
inline constexpr int kPsmCt24 = 1;
inline constexpr int kPsmCt16 = 2;
inline constexpr int kPsmCt16S = 10;
/** The depth formats of ZBUF. */
inline constexpr int kPsmZ32 = 0x30;
inline constexpr int kPsmZ24 = 0x31;
inline constexpr int kPsmZ16 = 0x32;
inline constexpr int kPsmZ16S = 0x3A;
/** The width of a GS buffer row in pixels per unit of FBW. */
inline constexpr int kPixelsPerFbw = 64;
/** The scale up to which the two fields of a frame are woven by row. At two each field gives every
 *  other row at its true height. Above it a woven edge would be a comb, so one field is shown. */
inline constexpr int kWovenScale = 2;
/** The guest byte that stands for one in a color or an alpha factor. */
inline constexpr float kUnitByte = 128.0f;
/** The largest guest byte of a color channel. */
inline constexpr float kMaxByte = 255.0f;
/** The bytes of texels the cache keeps before it drops the least recently used. */
inline constexpr uint64_t kTextureBudgetBytes = 256ull * 1024 * 1024;
/** The 64 word blocks of the 4 MiB of GS local memory, the span a BITBLTBUF or TEX0 base reaches.
 */
inline constexpr uint64_t kVramBlocks = 16384;
/** The mip levels a GS texture can name. */
inline constexpr size_t kMaxLevels = kGsMaxLevels;

/** How a frame buffer stores a pixel, as the share of a block row it takes. */
enum class Storage : uint8_t { Full, Half };

/** Names a target: its base, its row width and the storage class of its pixels. */
struct TargetKey {
    uint32_t base = 0, width = 0;
    Storage storage = Storage::Full;
    auto operator<=>(const TargetKey &) const = default;
};

/** The guest units a color channel and the alpha take for one draw. A textured draw modulates, so
 *  its color is the quad color as it is. Its alpha multiplies a texel byte that counts to 255, so
 *  it is brought down to the unit where 128 is one. An untextured draw writes the color as bytes.
 */
struct Units {
    float rgb, alpha;
};

/** How a clip space vertex lands inside the scissor span of the target. */
struct SpanMap {
    float ax, bx, ay, by;
    bool operator==(const SpanMap &) const = default;
};
/** The span map of a mesh in a target of a size. The guest draws the other field half a row
 *  higher, so a mesh is raised with it unless the guest draws are moved back down to share rows. */
SpanMap field_map(const GsTarget &gt, float target_w, float target_h, bool lowered);

/** How clip depth becomes the stored depth: z = w_share * w + z_share * z. The identity keeps the
 *  depth of the clip space. */
struct DepthMap {
    float w_share = 0, z_share = 1;
};

/** How a clipped polygon becomes triangles: the culling, the span map, the depth map and the color
 *  units. */
struct PolygonFrame {
    Cull cull;
    SpanMap map;
    DepthMap depth;
    Units units;
};

/** Appends the triangles of a mesh draw seen through a view projection, clipped and culled. */
void append_mesh(const MeshDraw &draw, const Mesh &geometry, const float *view_projection,
                 const PolygonFrame &frame, std::vector<MoTechGpuVertex> &out);

/** One mesh of a native draw, which lives as long as this. */
struct MeshSource {
    std::shared_ptr<const NativeDraw> owner;
    size_t index = 0;
    /** The mesh draw it names. */
    const MeshDraw &draw() const {
        return owner->meshes[index];
    }
};

/** Where the device puts a resident mesh seen through a view projection. The span map and the
 *  depth map are folded into the matrix, and the tint and the color units into its color. The
 * device cuts at the near plane of the mapped depth. */
MoTechGpuPlacement placement_of(const MeshDraw &draw, const float *view_projection,
                                const PolygonFrame &frame, uint32_t mesh);

/** Says whether every number of a placement is finite. The device refuses a whole list for one that
 *  is not. */
bool placeable(const MoTechGpuPlacement &placement);

/** The first index a draw of a mesh reads, and how many. */
std::pair<uint32_t, uint32_t> index_range(const MeshDraw &draw, const Mesh &geometry);

/** A mesh of a pass that knows the view of its tick, so it can be drawn again from another. */
struct PassMesh {
    MeshSource source;
    PolygonFrame frame{};
    MoTechGpuPipeline pipeline{};
    bool drawn = false; /**< It has a draw in the pass. One wholly out of view has none. */
    size_t at = 0;      /**< Its draw, or the draw it comes before. */
};

/** Triangles of the guest in a pass that show the world a mark describes. */
struct WorldRun {
    std::shared_ptr<const NativeDraw> mark;
    SpanMap map{};               /**< From clip space over w to target pixels. */
    double depth_units = 0;      /**< The guest depth that a vertex depth of one stands for. */
    uint32_t first = 0, end = 0; /**< Its vertices. */
};

/** Takes a clip position of a marked draw over to a later view. */
struct WorldStep {
    double matrix[sys::kMatrixFloats]{};
    double scale = 0, offset = 0; /**< The clip depth is scale * w + offset. */
    /** Works the step out. False when the view projection of the mark has no inverse. */
    bool set(const WorldMark &mark, const float *view_projection);
};

/** Appends a triangle of a run as the later view shows it, cut at the near plane. A triangle whose
 *  depth is none of the world stays as it is. */
void append_world(std::span<const MoTechGpuVertex> triangle, const WorldRun &run,
                  const WorldStep &step, std::vector<MoTechGpuVertex> &out);

/** A closed pass that can be drawn again, its draws in the order they were recorded. */
struct KeptPass {
    MoTechGpuPassCommand command{}; /**< What the pass clears. */
    std::vector<MoTechGpuDraw> draws;
    std::vector<MoTechGpuVertex> vertices;
    std::vector<PassMesh> meshes; /**< In the order of their place. */
    std::vector<WorldRun> worlds; /**< In the order of their vertices. */
    /** What the draws of resident meshes point at. */
    std::vector<std::shared_ptr<const MoTechGpuPlacement>> placements;
};

/** The passes a target took since its last full clear. */
struct Recording {
    std::vector<std::shared_ptr<const KeptPass>> passes;
    std::optional<uint64_t> since; /**< The field of the clear, none while nothing is recorded. */
    /** Lets the passes go and records again from a clear in a field. */
    void start(uint64_t field) {
        passes.clear();
        since = field;
    }
    /** Lets the passes go and records nothing until the next clear. */
    void stop() {
        passes.clear();
        since.reset();
    }
};

/** The recorded passes of one shown field and the size its target had. */
struct KeptField {
    sys::Size size{0, 0};
    std::vector<std::shared_ptr<const KeptPass>> passes;
    /** Shares the passes of a recording, in the storage this has. */
    void keep(sys::Size target, const Recording &recording) {
        size = target;
        passes = recording.passes;
    }
};

/** What a display showed. */
struct KeptFrame {
    uint64_t field = 0; /**< The field of the display, zero for none. */
    KeptField shown, other;
    /** Lets the passes go and holds no display. */
    void clear() {
        field = 0;
        shown.passes.clear();
        other.passes.clear();
    }
};

/** The shown fields that are kept. The host takes a field a tick after its display and holds it for
 *  one more, while the raster thread goes on. */
inline constexpr size_t kKeptFrames = 4;

/** A target a kept field is drawn again into. */
struct RedrawTarget {
    uint32_t name = MOTECH_GPU_NO_NAME;
    sys::Size size{0, 0};
};

class LaterViews;

/** One live color target and the depth attachment that comes with it. */
struct TargetRec {
    uint32_t name = MOTECH_GPU_NO_NAME;
    TargetKey key;
    int psm = kPsmCt32;
    int rows = 0;         /**< GS rows the target holds, grown by the scissors seen. */
    int columns = 0;      /**< The widest scissor seen, in GS pixels. */
    sys::Size size{0, 0}; /**< The device size in target pixels. */
    uint64_t version = 0; /**< Grows with every write, so a copy knows it went stale. */
    std::optional<uint32_t> depth_base; /**< The ZBUF base a depth testing draw named. */
    int depth_psm = kPsmZ32;
    uint64_t depth_tick = 0; /**< When the depth was last written, to find the latest target. */
    /** The color target that holds the depth as values, made when the guest first reads it. */
    uint32_t depth_view = MOTECH_GPU_NO_NAME;
    uint64_t world_until = 0; /**< Holds world draws for the displays before this one. */
    Recording recording;      /**< Kept only while meshes that can turn are drawn. */
};

/** Names a cached texture: the registry epoch and the handle of every mip level. */
struct TextureKey {
    uint64_t epoch = 0;
    std::array<TextureHandle, kMaxLevels> levels{};
    auto operator<=>(const TextureKey &) const = default;
};

/** One texture the device holds for the registry. */
struct TextureRec {
    uint32_t name = MOTECH_GPU_NO_NAME;
    uint64_t bytes = 0, used = 0;
    uint32_t alpha = 0; /**< The largest alpha byte of its texels. */
};

/** A wipe of all of local memory through one buffer, before anything else drew into it. It waits
 *  until something else draws, reads or shows the buffer, so a wipe alone never makes a target
 *  that claims every page. */
struct PendingClear {
    std::optional<uint32_t> color;
    std::optional<float> depth;
};

/** The fields a target shown before a reset stays on the device, for a frame still on its way. */
inline constexpr int kRetiredPresents = 2;

/** A target a reset dropped from the table that the device keeps for a few more fields. */
struct RetiredTarget {
    uint32_t name;
    int presents;
};

/** The displays a world draw marks its target for. A frame that runs past a vsync draws its HUD
 *  a field after its world. */
inline constexpr uint64_t kWorldFields = 2;

/** The view of a target the device holds as a texture, until the target is written again. */
struct CopyRec {
    uint32_t name = MOTECH_GPU_NO_NAME;
    sys::Size size{0, 0};
    uint64_t version = 0;
    bool fresh = false;
};

/** The objects that bring a scaled depth view down to one pixel per GS pixel. */
struct DepthProbe {
    uint32_t texture = MOTECH_GPU_NO_NAME, target = MOTECH_GPU_NO_NAME;
    sys::Size from{0, 0}, size{0, 0};
};

/** The columns and rows a 2D draw covers, in target pixels. */
struct FlatBox {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

/** The picture the 2D draws of a pass are placed in, in target pixels. */
struct FlatFrame {
    float width = 0, height = 0;
    float slack = 0;                /**< How far short of an edge still reaches it, one GS pixel. */
    bool anchored = false;          /**< Elements at the sides hold to their edge. */
    float inset_x = 0, inset_y = 0; /**< How far elements at the edges move in, for a safe zone. */
};

/** Where one 2D draw goes: the column that stays put, and whether its element covers the whole
 *  picture. */
struct FlatPlace {
    float anchor = 0;
    bool backdrop = false;
    float shift_x = 0, shift_y = 0; /**< The move into the safe zone. */
};

/** Says whether a draw is placed on the screen: no perspective and nothing of the world over it. */
bool screen_space(const GsDraw &draw);
/** Says whether a draw is a depth tested triangle in perspective. */
bool world_space(const GsDraw &draw);
/** Says whether a box reaches the left and the right edge of the frame. */
bool covers_width(const FlatBox &box, const FlatFrame &frame);
/** Says whether a box reaches the top and the bottom edge of the frame. */
bool covers_height(const FlatBox &box, const FlatFrame &frame);
/** A corner of a 2D draw. */
struct FlatCorner {
    float x, y;
    size_t draw;
};

/** Room to place the 2D draws of a pass, kept so a steady field allocates nothing. */
struct FlatRoom {
    std::vector<FlatCorner> corners;
    std::vector<size_t> parent; /**< The way from each draw to the root of its element. */
    std::vector<size_t> order;  /**< The draws from left to right. */
    std::vector<FlatBox> whole; /**< The box of each element, at its root. */
    std::vector<FlatPlace> places;
};

/** Joins touching boxes into elements and places each element. The room holds one place per box. */
void place_flat(std::span<const FlatBox> boxes, const FlatFrame &frame, FlatRoom &room);

/** One recorded 2D draw: its vertices and the draw of the pass it starts at. */
struct FlatDraw {
    uint32_t first = 0, end = 0;
    size_t at = 0;
    bool textured = false;
};

/** Takes out the 2D draws of an effect over the world, such as the damage flash: a mesh that spills
 *  past both sides of the frame. It keeps the whole width and joins no element. */
void drop_overlays(std::span<const MoTechGpuVertex> vertices, const FlatFrame &frame,
                   std::vector<FlatDraw> &flat, std::vector<FlatBox> &boxes, FlatRoom &room);

/** A resident draw of the open pass, with what it takes to work out its triangles on the CPU. The
 *  registry keeps the geometry in place until it is cleared, and a clear ends the pass first. */
struct ResidentDraw {
    const MoTechGpuPlacement *placement = nullptr;
    const Mesh *geometry = nullptr;
    MeshSource source;
    PolygonFrame frame{};
};

/** The pass the recorder has open: the target it draws into, what it clears first and its draws. */
struct OpenPass {
    uint32_t target = MOTECH_GPU_NO_NAME;
    std::optional<uint32_t> color; /**< The clear color, 0xAABBGGRR. */
    std::optional<float> depth;    /**< The clear depth, 0 to 1. */
    std::vector<MoTechGpuDraw> draws;
    /** The vertices of the draws. They go to the list when the pass closes, in the order of its
     *  calls, since a call takes one unbroken run of them. */
    std::vector<MoTechGpuVertex> vertices;
    /** The second halves of bright draws. They wait as long as every draw replaces its pixels, so
     *  that the device can still join neighbors into one call. */
    std::vector<MoTechGpuDraw> second;
    std::vector<FlatDraw> flat;   /**< The 2D draws to place, in the order of their vertices. */
    std::vector<FlatBox> boxes;   /**< The box of each of them. */
    std::vector<PassMesh> meshes; /**< The meshes that can be drawn again. */
    std::vector<WorldRun> worlds; /**< The guest draws that can. */
    /** What the draws of resident meshes point at. */
    std::vector<std::shared_ptr<const MoTechGpuPlacement>> placements;
    std::vector<ResidentDraw> residents; /**< For a depth that the guest reads. */
};

/** Owns the storage of the kept passes. A pass that no recording and no kept frame shares any more
 *  is idle, and its storage serves a later one, so a steady field allocates nothing. The bridge
 *  shares and drops passes under its lock alone, so the count of the sharers is exact. */
class PassRoom {
  public:
    /** Copies a pass into the idle storage that fits it best, or into new storage. */
    std::shared_ptr<const KeptPass> keep(const MoTechGpuPassCommand &command, const OpenPass &pass);
    /** Drops the native draws that idle passes still share, so a mesh lives no longer than the
     *  frames that show it. */
    void let_go();
    /** Frees the storage. A pass that is still shared lives until its last sharer is gone. */
    void clear() {
        passes_.clear();
    }

  private:
    std::vector<std::shared_ptr<KeptPass>> passes_;
};

/** The pixels a draw can touch, right and bottom excluded. */
struct PixelBox {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

/** The draws of one pipeline that become neighbors, chained in the order they were recorded. */
struct DrawGroup {
    size_t head, tail;
    PixelBox box; /**< Holds the box of every member. */
};

/** How far back a draw looks for its pipeline, in boxes compared, so a long pass stays linear. */
inline constexpr int kCoalesceReach = 512;

/** Room to order the draws of a pass, kept so a steady field allocates nothing. */
struct CoalesceRoom {
    std::vector<PixelBox> boxes;
    std::vector<size_t> next; /**< The next member of the group of each draw. */
    std::vector<DrawGroup> groups;
    std::vector<MoTechGpuDraw> draws; /**< The result. */
    std::vector<uint32_t> placed;     /**< Where the vertices at each old index went. */
};

/** Orders the draws of a pass so that draws of one pipeline are neighbors. A draw only moves ahead
 *  of draws whose pixels it cannot touch, so every pixel sees its draws in the recorded order. The
 *  result is in the room, and its draws still name the old vertices. */
void coalesce(std::span<const MoTechGpuDraw> draws, std::span<const MoTechGpuVertex> vertices,
              CoalesceRoom &room);

/** The features of one draw the pipeline could not express, counted by the caller. */
struct Unsupported {
    bool blend = false, mask = false, date = false, pabe = false, colclamp = false;
};

/** The pipelines one GS draw becomes: the main one and, for an alpha test fail mode, the one that
 *  draws the failing fragments. A bright draw weighs its color by more than one, which no device
 *  can. It is drawn twice with half the weight, and `second` is the other half. */
struct PipelinePlan {
    MoTechGpuPipeline main;
    std::optional<MoTechGpuPipeline> second;
    bool half_alpha = false; /**< The two halves take vertices with half the alpha. */
    std::optional<MoTechGpuPipeline> failing;
};

/** The target pixels that a run of GS pixels covers on one axis. */
struct Span {
    int first, count;
};

/** The samplers of a material: of its texture and of its lightmap, empty for what it lacks. */
struct NativeSamplers {
    std::optional<MoTechGpuSampler> texture, lightmap;
};

/** What a native draw records besides the target record: the GS target it draws into, its material
 *  and the samplers of it. */
struct NativeJob {
    const GsTarget &target;
    const MaterialDef &material;
    const NativeSamplers &samplers;
};

/** The bits of the color mask of a pipeline. */
inline constexpr uint32_t kMaskRed = 1, kMaskGreen = 2, kMaskBlue = 4, kMaskAlpha = 8;
inline constexpr uint32_t kMaskAll = kMaskRed | kMaskGreen | kMaskBlue | kMaskAlpha;

/** The pipeline every draw of the GS starts from: guest units, no blend, no test, no depth write
 * and every channel written. */
MoTechGpuPipeline base_pipeline(MoTechGpuSpace space, sys::Rect scissor);
/** A sampler that reads the texture as it is: nearest, repeated, modulated, with its own alpha. */
MoTechGpuSampler base_sampler(uint32_t texture);

/** Picks the storage class of a frame buffer format, failing fast on a format that cannot be one.
 */
Storage storage_of(int psm);
/** Blocks one pixel row of a buffer takes in the address space, for the overlap tests. */
uint32_t row_blocks(Storage storage, uint32_t width);
/** The largest depth value of a ZBUF format. */
uint32_t depth_max(int zpsm);
/** Converts a scissor in GS pixels into target pixels at a scale, empty when it holds no pixel. */
sys::Rect scissor_rect(const GsTarget &target, sys::Scale scale);
/** Places a run of GS pixels in a target of a size. It gets one pixel at least. */
Span span_of(sys::Scale scale, int gs, int count, int limit);
/** Builds the sampler of a draw for a texture the device holds. */
MoTechGpuSampler make_sampler(const GsTexture &texture, uint32_t name, float uv_scale);
/** The largest source alpha a draw can reach, where 1 is the guest byte 128. A textured draw also
 *  names the largest alpha byte of its texture, zero for one that is not known. */
float strongest_alpha(const GsDraw &draw, bool textured, uint32_t texture_alpha);
/** Says whether a draw covers what lies under it: no part of the old color stays, and the depth is
 *  tested and written. */
bool replaces(const MoTechGpuPipeline &pipeline);
/** Folds the TEST, ALPHA, mask and fog state of a draw into pipelines and flags what is lost. The
 *  strongest alpha tells whether the draw needs two halves. */
PipelinePlan plan_pipeline(const GsDraw &draw, sys::Rect scissor, const MoTechGpuSampler *sampler,
                           float strongest, Unsupported &lost);
/** Appends the vertices of the triangles a primitive covers, in target pixels. */
void append_vertices(const GsDraw &draw, sys::Scale scale, std::vector<MoTechGpuVertex> &out);
/** Turns FBMASK into the channel bits a draw writes, flagging a mask that is not whole channels. */
uint32_t color_mask(const GsTarget &target, Unsupported &lost);
/** Turns a guest byte of color or alpha into the unit of a vertex. */
float unit_of(float byte);
/** Packs the color of a flat vertex into 0xAABBGGRR. */
uint32_t pack_color(const GsVertex &vertex);

/** Everything plan_pipeline reads of a draw, so two equal keys give one plan. */
struct PlanKey {
    GsPixelState state{};
    int fpsm = 0;
    uint32_t fbmask = 0;
    bool zmsk = false;
    sys::Rect scissor{0, 0, 0, 0};
    bool textured = false;
    MoTechGpuSampler sampler{};
    float strongest = 0.0f;
};

/** A plan the recorder made before, with what it lost. */
struct CachedPlan {
    PlanKey key;
    PipelinePlan plan{};
    Unsupported lost;
    bool used = false;
};

/** The plans of the states seen last. A game alternates between few of them, so a small ring
 *  holds them, and the oldest makes room. */
inline constexpr size_t kPlanCacheSize = 16;

/** The state of the bridge: one recorder, the target table and the texture cache. Every method
 *  runs with the lock held by the free function that called it. */
class Bridge {
  public:
    std::mutex lock;
    std::atomic<uint64_t> wanted_scale;   /**< The scale asked for, packed by pack_scale. */
    std::atomic<float> squeeze{1.0f};     /**< The share of its width a 2D draw keeps. */
    std::atomic<bool> anchor_sides{true}; /**< Gameplay elements at the sides hold to them. */
    std::atomic<float> safe_share{0.0f};  /**< The share of each dimension kept clear. */
    GsGpuCounters counters{};

    /** Starts at the scale of the guest. */
    Bridge();

    /** Records a draw of a primitive. */
    void draw(const GsDraw &draw);
    /** Records a native quad or mesh draw. */
    void native(uint64_t id, const GsTarget &target);
    /** Tells whether a live target owns pages that the range touches. */
    bool covers(int psm, uint32_t bp, uint32_t bw, sys::Size size) const;
    /** Uploads guest pixels into the target that owns the pages. */
    void written(int psm, uint32_t bp, uint32_t bw, sys::Rect rect, std::span<const uint32_t> rgba);
    /** Reads pages of a target back as guest pixels, empty with no owner. */
    std::vector<uint32_t> needed(int psm, uint32_t bp, uint32_t bw, sys::Rect rect);
    /** Reads a 16 bit depth buffer back, row by row, empty when no target holds it. */
    std::vector<uint16_t> depth_needed(int psm, uint32_t bp, uint32_t bw, sys::Rect rect);
    /** Ends the field and names the display. */
    bool present(const GsDisplay &display, sys::GpuDisplay &out);
    /** Draws the kept frame of a display again, its meshes seen from a later view. */
    bool redraw(sys::GpuDisplay &display, const LaterView &later);
    /** Drops every object and zeroes the counters. */
    void reset();

    /** Brings the texture cache to the registry epoch and the targets to the scale. */
    void sync();
    /** Finds or makes the target of a draw and grows it to the rows of its scissor. */
    TargetRec &target(const GsTarget &gt, int columns, int rows);
    /** Opens a pass on the target, or keeps the open one when it is the same. */
    void begin_pass(TargetRec &rec);
    /** Appends vertices to the open pass and returns the index of the first. */
    uint32_t add_vertices(std::span<const MoTechGpuVertex> vertices);
    /** Adds a draw of recorded vertices to the open pass. */
    void add_draw(const MoTechGpuPipeline &pipeline, uint32_t first, uint32_t count);
    /** Finds the device texture of registered levels, uploading it once per epoch. */
    const TextureRec &texture_of(const std::array<TextureHandle, kMaxLevels> &levels, size_t count);

  private:
    sys::GpuList list_;
    OpenPass pass_;
    CoalesceRoom room_;
    FlatRoom flat_room_;
    PassRoom pass_room_;
    /** Room that the recording of one draw or upload fills over and over, so it is allocated once
     *  and then only grows. */
    std::vector<MoTechGpuVertex> vertices_;
    std::vector<size_t> columns_, rows_;
    std::vector<uint32_t> placed_;
    std::map<TargetKey, TargetRec> targets_;
    std::map<TargetKey, PendingClear> pending_;
    std::vector<RetiredTarget> retired_;
    std::map<uint32_t, CopyRec> copies_;
    std::map<TextureKey, TextureRec> textures_;
    std::map<MeshHandle, uint32_t> mesh_names_; /**< The resident meshes of this registry epoch. */
    /** What the draws of resident meshes of a redrawn pass point at. */
    std::vector<std::shared_ptr<const MoTechGpuPlacement>> redraw_placements_;
    uint32_t next_name_ = 1; /**< One counter for targets, textures and meshes. */
    uint64_t texture_tick_ = 0, texture_total_ = 0, epoch_ = 0, field_ = 0;
    sys::Scale scale_;         /**< The scale every target has now. */
    sys::Size reserved_{0, 0}; /**< The most GS columns and rows of any target or copy. */
    bool fields_ = false;      /**< The last display was one of two fields. */
    std::array<uint32_t, 2> shown_{};
    uint32_t shown_fbw_ = 0; /**< The buffer width of the last display, none before the first. */
    sys::Size shown_size_{0, 0}; /**< Its columns and rows from the buffer corner, in GS pixels. */
    std::array<CachedPlan, kPlanCacheSize> plans_{};
    size_t next_plan_ = 0;
    uint64_t depth_clock_ = 0;
    uint32_t depth_ramp_ = MOTECH_GPU_NO_NAME;
    DepthProbe probe_;
    std::vector<MoTechGpuDraw> depth_draws_; /**< Room for the draws of one depth pass. */
    std::vector<MoTechGpuVertex> depth_vertices_;
    std::array<KeptFrame, kKeptFrames> kept_{};
    std::array<RedrawTarget, 2> redrawn_{}; /**< Of the shown field and of the other one. */
    std::vector<MoTechGpuDraw> redraws_;    /**< Room for the draws of one pass drawn again. */
    uint64_t turning_until_ = 0; /**< Passes are kept for the displays before this one. */
    std::shared_ptr<const NativeDraw> world_; /**< The mark in force, none for a still draw. */

    const CachedPlan &plan_of(const GsDraw &draw, sys::Rect scissor,
                              const MoTechGpuSampler *sampler, float strongest);
    void apply_scale();
    void stretch(TargetRec &rec, sys::Size before);
    void reserve(int columns, int rows);
    void settle();
    void record(const GsDraw &draw, const PipelinePlan &plan);
    void note_layout(TargetRec &rec, const GsDraw &draw, const FlatDraw &flat);
    FlatFrame flat_frame(const TargetRec &rec) const;
    void place_flat_draws();
    void squeeze_scissors(std::span<const FlatPlace> places, float kept, const FlatFrame &frame);
    void add_bars(std::span<const FlatPlace> places, float kept, const FlatFrame &frame);
    void ensure_rows(TargetRec &rec, int rows);
    void grow(TargetRec &rec, int rows);
    TargetRec *named(uint32_t name);
    uint32_t pair_fields(TargetRec &rec, uint32_t other);
    void flush_pass();
    void place_vertices(std::span<const MoTechGpuVertex> staged, sys::GpuList &list);
    void turn_soon();
    void note_mesh(PassMesh mesh);
    void note_world(const GsTarget &gt, uint32_t first);
    void keep_pass(const MoTechGpuPassCommand &pass);
    uint64_t keep_frame(const sys::GpuDisplay &display, const TargetRec &rec);
    void forget_kept();
    void rebuild_mesh(const PassMesh &mesh, LaterViews &views);
    void rebuild_draw(const KeptPass &pass, const MoTechGpuDraw &draw, LaterViews &views);
    void rebuild(const KeptPass &pass, LaterViews &views);
    void redraw_field(const KeptField &field, RedrawTarget &into, LaterViews &views,
                      sys::GpuList &list);
    void flush_list();
    void clear(TargetRec &rec, std::optional<uint32_t> color, std::optional<float> depth);
    void drop_textures();
    void age_retired();
    void evict_for(uint64_t bytes);
    bool alias_draw(const GsDraw &draw);
    std::optional<PendingClear> clear_of(const GsDraw &draw) const;
    bool flat_clear(const GsDraw &draw);
    bool resolve_texture(const GsDraw &draw, MoTechGpuSampler &sampler, uint32_t &alpha);
    uint32_t copy_of(TargetRec &source, sys::Size region, float &uv_scale);
    TargetRec *owner(uint32_t bp, int &row_offset);
    void stage_depth_draws();
    void record_depth_pass(const TargetRec &rec, std::optional<float> cleared);
    void make_depth_ramp();
    void make_depth_view(TargetRec &rec);
    void resize_depth_view(const TargetRec &rec, bool depth_lost);
    TargetRec *depth_owner(uint32_t bp);
    uint32_t probe_of(const TargetRec &rec, sys::Rect rect);
    void drop_depth_objects();
    NativeSamplers samplers_of(const MaterialDef &material);
    void native_quads(TargetRec &rec, const NativeJob &job, const NativeDraw &draw);
    void native_mesh(TargetRec &rec, const NativeJob &job, const MeshSource &source,
                     const Mesh &geometry);
    uint32_t mesh_of(MeshHandle handle, const Mesh &geometry);
    void add_resident(const MoTechGpuPipeline &pipeline, const MeshSource &source,
                      const PolygonFrame &frame, const Mesh &geometry);
    void stage_resident_depth();
};

/** Packs a scale into one word, so another thread can hand it over at once. */
constexpr uint64_t pack_scale(sys::Scale scale) {
    constexpr int kWordBits = 32;
    return uint64_t(uint32_t(scale.num)) << kWordBits | uint32_t(scale.den);
}
/** Unpacks a scale that pack_scale packed. */
constexpr sys::Scale unpack_scale(uint64_t packed) {
    constexpr int kWordBits = 32;
    return {int(uint32_t(packed >> kWordBits)), int(uint32_t(packed))};
}

/** The one bridge of the process. */
Bridge &instance();
} // namespace dfs::renderer::bridge
