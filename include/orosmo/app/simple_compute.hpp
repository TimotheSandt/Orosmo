// Compute shaders in the simple API (API-42) : programs of the game's `assets/shaders` that run on the GPU, on buffers and images
// that stay there, shown on shapes and on a height plane without going back through the CPU, read back now and then.
//
//     struct Erosion : Scene
//     {
//         Compute flow;
//         GpuImage ground, next;
//         void start() override
//         {
//             flow = compute("shaders/erosion.comp");      // assets/shaders/erosion.comp ; reloaded while the game runs (debug)
//             ground = gpuImage(256, 256, GpuFormat::R32F);
//             next = gpuImage(256, 256, GpuFormat::R32F);
//             heightPlane(ground, {.size = {20.0f, 3.0f, 20.0f}});
//         }
//         void update(float) override
//         {
//             for (int i = 0; i < 50; ++i) // 50 steps per picture, in this order
//             {
//                 flow.bind(0, ground).bind(1, next).set("rate", 0.2f).runOver(256, 256);
//                 swap(ground, next);      // the plane, the bindings and every copy of `ground` now show the new heights
//             }
//         }
//     };
//
// When it runs. The calls of a picture that reach the GPU (`write`, `run`, `read`) are kept in the order of the calls, from the
// scene and the monitors alike, and done on the GPU when the picture is submitted, BEFORE the scene is drawn : the picture of the
// same frame shows their result (shapes, height planes, effects). The engine puts the barriers between two of them. A value given
// by `set` or `bind` is taken at the `run` that follows : later changes do not touch the runs already asked.
//
// Reading back. `read` copies at its place in the order, then calls the code on the main thread at the start of the picture
// `framesInFlight + 1` later (3 pictures later with the 2 pictures in flight of the engine), when the GPU has finished : never a
// wait. Once per call, before `update` of that picture.
//
// Life. Everything is freed when the scene that made it is left (a monitor's lasts the whole game) ; a handle kept beyond does
// nothing (`!handle`) and says so once. A reload of the scenes that keeps their values keeps the buffers, images, programs and
// effects ; the `read` callbacks not called yet are dropped (code of the old library, as `after`) : ask again in `reloaded()`. A
// reload that restarts the scene frees them, and `start` makes them again.
//
// Errors. A program that does not compile logs `file:line: message` and gives a `Compute` that does nothing (`!compute`,
// `error()`) : the game goes on, and in the debug build it is compiled again when its file changes. A misuse (a binding
// missing, a parameter of no such name...) is logged once per program and the call does nothing.
//
// Same result everywhere ? Not with floating point : two graphics cards or drivers may round a `float` differently (fused
// multiply-add, `exp`, `sin`...) ; the same machine and driver usually repeat a result, without promise. For results identical on every
// machine (a replay, a network game), compute with integers or fixed point in the shader (`int`, `uint`, `R32UI`). Nothing here
// draws at random or reads a clock : the seed and the time are what the game gives to `set`.
#pragma once

#include <orosmo/core/math_types.hpp>

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace oro
{

using Vec2 = orosmo::core::Vec2;
using Vec3 = orosmo::core::Vec3;
using Vec4 = orosmo::core::Vec4;

class Scene;
class Game;

// Texel formats of a `GpuImage`, and the format qualifier a shader gives them when it writes them (`image2D`).
//   R32F    : one float           `r32f`     heights, densities
//   RG32F   : two floats          `rg32f`    water and sediment, velocities
//   RGBA16F : four half floats    `rgba16f`  colours of light
//   RGBA8   : four bytes 0 to 1   `rgba8`    colours (the default)
//   R32UI   : one unsigned int    `r32ui`    integers : the same result on every machine, atomics
// Sampled (`sampler2D`, a texture of a shape) : R32F, RG32F and R32UI are read texel by texel (no filtering : not every card
// filters 32-bit texels), RGBA16F and RGBA8 are filtered. A R32UI image is read as `usampler2D` / `uimage2D`, in compute programs
// only : not shown on a shape nor by a `heightPlane`.
enum class GpuFormat : std::uint8_t
{
    R32F,
    RG32F,
    RGBA16F,
    RGBA8,
    R32UI,
};

namespace detail
{
struct GpuBufferState; // simple_compute.cpp
struct GpuImageState;
struct ComputeState;
class ComputeHub;

// The element type of the `std::span<const T>` a `read` callback takes.
template <class T> struct SpanElement
{
    static constexpr bool kValid = false;
};
template <class T> struct SpanElement<std::span<const T>>
{
    static constexpr bool kValid = true;
    using type = T;
};
template <class F> struct ReadArgument : ReadArgument<decltype(&F::operator())>
{
};
template <class C, class R, class A> struct ReadArgument<R (C::*)(A) const>
{
    using type = std::remove_cvref_t<A>;
};
template <class C, class R, class A> struct ReadArgument<R (C::*)(A)>
{
    using type = std::remove_cvref_t<A>;
};
template <class R, class A> struct ReadArgument<R (*)(A)>
{
    using type = std::remove_cvref_t<A>;
};
// What a `read` callback receives : the bytes copied back, given as the elements the callback asks for.
template <class F> std::function<void(std::span<const std::byte>)> typedReader(F callback)
{
    using Argument = typename ReadArgument<std::decay_t<F>>::type;
    static_assert(SpanElement<Argument>::kValid, "read: the callback takes a std::span<const T>, T the type of an element");
    using T = typename SpanElement<Argument>::type;
    static_assert(std::is_trivially_copyable_v<T>, "read: T must be trivially copyable");
    return [callback = std::move(callback)](std::span<const std::byte> bytes) mutable
    {
        std::vector<T> values(bytes.size() / sizeof(T));
        if (!values.empty())
            std::memcpy(values.data(), bytes.data(), values.size() * sizeof(T));
        callback(std::span<const T>(values));
    };
}
// A value given by name (`set`) : up to four numbers, converted to the type of the member of that name when the program runs.
struct ParamValue
{
    std::string name;
    std::array<double, 4> values{};
    std::uint32_t count = 1;
};
} // namespace detail

// A buffer of the GPU (`Scene::gpuBuffer<T>(count)`) : `buffer` (std430) in a shader. A handle : copies name the same buffer.
// Made filled with zeros.
class GpuBuffer
{
  public:
    GpuBuffer() = default;
    // Made, and the scene that made it still there.
    explicit operator bool() const noexcept;
    std::size_t count() const noexcept;       // elements
    std::size_t elementSize() const noexcept; // bytes of one, `sizeof(T)` of `gpuBuffer<T>`
    // From the CPU, `values` written from element `first`, in the order of the calls with the runs (see the top). Too many values
    // for the buffer : refused and logged.
    template <class T> void write(std::span<const T> values, std::size_t first = 0) const
    {
        static_assert(std::is_trivially_copyable_v<T>, "write: T must be trivially copyable");
        writeBytes(std::as_bytes(values), first, "GpuBuffer::write");
    }
    template <class T> void write(const std::vector<T> &values, std::size_t first = 0) const { write(std::span<const T>(values), first); }
    // Back to the CPU without waiting : `callback(std::span<const T> values)` on the main thread, at the picture said at the top.
    //     heights.read([this](std::span<const float> h) { highest = *std::max_element(h.begin(), h.end()); });
    template <class F> void read(F callback) const { readBytes(detail::typedReader(std::move(callback)), "GpuBuffer::read"); }
    // `a` and `b` exchange their contents : every copy of `a` (a binding, a shape) now shows what `b` held, and the other way
    // round. Same size of element and count, else refused and logged. Free, done at once (no copy).
    friend void swap(GpuBuffer &a, GpuBuffer &b);

  private:
    friend class Scene;
    friend class Compute;
    friend class Effect;
    friend class detail::ComputeHub;
    void writeBytes(std::span<const std::byte> bytes, std::size_t first, const char *call) const;
    void readBytes(std::function<void(std::span<const std::byte>)> callback, const char *call) const;
    std::shared_ptr<detail::GpuBufferState> state_;
};

// An image of the GPU, 2D (`Scene::gpuImage(width, height, format)`) : `image2D` to write, `sampler2D` to read, in a shader ; the
// texture of a shape (`Shape::image`) ; the heights of a plane (`heightPlane`). A handle : copies name the same image. Rows are
// counted from the top (row 0 is the first of `write` and `read`). Made filled with zeros.
class GpuImage
{
  public:
    GpuImage() = default;
    explicit operator bool() const noexcept;
    std::uint32_t width() const noexcept;
    std::uint32_t height() const noexcept;
    GpuFormat format() const noexcept;
    // The whole image from the CPU, row 0 first : `width * height` texels (R32F : one float each ; RGBA8 : four bytes...). Another
    // number of bytes : refused and logged. In the order of the calls with the runs.
    template <class T> void write(std::span<const T> texels) const
    {
        static_assert(std::is_trivially_copyable_v<T>, "write: T must be trivially copyable");
        writeBytes(std::as_bytes(texels), "GpuImage::write");
    }
    template <class T> void write(const std::vector<T> &texels) const { write(std::span<const T>(texels)); }
    // The whole image back to the CPU, row 0 first, as `GpuBuffer::read`.
    template <class F> void read(F callback) const { readBytes(detail::typedReader(std::move(callback)), "GpuImage::read"); }
    // As for buffers : same size and format, else refused.
    friend void swap(GpuImage &a, GpuImage &b);

  private:
    friend class Scene;
    friend class Game;
    friend class Compute;
    friend class Effect;
    friend class detail::ComputeHub;
    void writeBytes(std::span<const std::byte> bytes, const char *call) const;
    void readBytes(std::function<void(std::span<const std::byte>)> callback, const char *call) const;
    std::shared_ptr<detail::GpuImageState> state_;
};

// A compute program (`Scene::compute(path)`). A handle : copies share the program, its bindings and its parameters.
//
// Bindings : `bind(slot, resource)` gives the resource of `layout(set = 0, binding = slot)` (slots 0 to 7, set 0 only : the one
// every driver has room for). A buffer for a `buffer` or `uniform` block, an image for an `image2D` (written, `rgba8`...) or a
// `sampler2D` (read). Each binding the program declares must be given before a `run`.
//
// Parameters : the members of its `layout(push_constant) uniform` block (at most 128 bytes), by name :
//     layout(push_constant) uniform Params { float rate; int size; vec2 wind; } params;   // in the shader
//     flow.set("rate", 0.2f).set("size", 256).set("wind", Vec2{1, 0});                     // in the game
// A number is converted to the type of the member (float, int, uint, bool) ; a vector must have its size. Or the whole block at
// once from a struct of the same layout : `flow.params(MyParams{...})` (the named values are written over it).
class Compute
{
  public:
    Compute() = default;
    // Compiled (now or by a reload) and its scene still there.
    bool ok() const noexcept;
    explicit operator bool() const noexcept { return ok(); }
    const std::string &error() const noexcept;               // the last compilation error ; empty : none
    const std::string &path() const noexcept;                // as given to `compute`
    std::array<std::uint32_t, 3> localSize() const noexcept; // `layout(local_size_x...)` ; zeros when not compiled

    const Compute &bind(std::uint32_t slot, const GpuBuffer &buffer) const;
    const Compute &bind(std::uint32_t slot, const GpuImage &image) const;
    template <class T>
        requires std::is_arithmetic_v<T>
    const Compute &set(std::string_view name, T value) const
    {
        return setValues(name, {static_cast<double>(value), 0.0, 0.0, 0.0}, 1);
    }
    const Compute &set(std::string_view name, Vec2 value) const { return setValues(name, {value.x, value.y, 0.0, 0.0}, 2); }
    const Compute &set(std::string_view name, Vec3 value) const { return setValues(name, {value.x, value.y, value.z, 0.0}, 3); }
    const Compute &set(std::string_view name, Vec4 value) const { return setValues(name, {value.x, value.y, value.z, value.w}, 4); }
    template <class T> const Compute &params(const T &values) const
    {
        static_assert(std::is_trivially_copyable_v<T>, "params: T must be trivially copyable");
        return setBytes(std::as_bytes(std::span<const T>(&values, 1)));
    }
    // `groupsX * groupsY * groupsZ` groups of `localSize()` invocations. Several per picture : done in the order of the calls.
    const Compute &run(std::uint32_t groupsX, std::uint32_t groupsY = 1, std::uint32_t groupsZ = 1) const;
    // Enough groups to cover `width * height * depth` invocations (rounded up : the shader checks its bounds).
    const Compute &runOver(std::uint32_t width, std::uint32_t height = 1, std::uint32_t depth = 1) const;

  private:
    friend class Scene;
    friend class detail::ComputeHub;
    const Compute &setValues(std::string_view name, std::array<double, 4> values, std::uint32_t count) const;
    const Compute &setBytes(std::span<const std::byte> bytes) const;
    std::shared_ptr<detail::ComputeState> state_;
};

// An effect on the picture of the scene (`Scene::addEffect(path)`), done after the scene and its own effects, before the
// interface, in the order of the calls. The program reads the picture and writes the new one :
//
//     #version 450
//     layout(local_size_x = 8, local_size_y = 8) in;
//     layout(set = 0, binding = 0) uniform sampler2D scene;                       // the picture so far
//     layout(set = 0, binding = 1, OROSMO_EFFECT_FORMAT) writeonly uniform image2D result; // the picture after the effect
//     void main()
//     {
//         ivec2 p = ivec2(gl_GlobalInvocationID.xy);
//         if (any(greaterThanEqual(p, imageSize(result)))) return;
//         vec4 c = texelFetch(scene, p, 0);
//         imageStore(result, p, vec4(vec3(dot(c.rgb, vec3(0.299, 0.587, 0.114))), c.a));
//     }
//
// `OROSMO_EFFECT_FORMAT` is given by the engine (`rgba8`, or `rgba16f` for a picture in high range). Run once per picture over the
// whole picture. Slots 2 to 7 take the game's buffers and images (`bind`), parameters as for `Compute`.
class Effect
{
  public:
    Effect() = default;
    bool ok() const noexcept; // compiled, in place, its scene still there
    explicit operator bool() const noexcept { return ok(); }
    const std::string &error() const noexcept;
    const Effect &bind(std::uint32_t slot, const GpuBuffer &buffer) const;
    const Effect &bind(std::uint32_t slot, const GpuImage &image) const;
    template <class T>
        requires std::is_arithmetic_v<T>
    const Effect &set(std::string_view name, T value) const
    {
        return setValues(name, {static_cast<double>(value), 0.0, 0.0, 0.0}, 1);
    }
    const Effect &set(std::string_view name, Vec2 value) const { return setValues(name, {value.x, value.y, 0.0, 0.0}, 2); }
    const Effect &set(std::string_view name, Vec3 value) const { return setValues(name, {value.x, value.y, value.z, 0.0}, 3); }
    const Effect &set(std::string_view name, Vec4 value) const { return setValues(name, {value.x, value.y, value.z, value.w}, 4); }
    template <class T> const Effect &params(const T &values) const
    {
        static_assert(std::is_trivially_copyable_v<T>, "params: T must be trivially copyable");
        return setBytes(std::as_bytes(std::span<const T>(&values, 1)));
    }
    // The picture no longer goes through it (from the next picture). Again, or on an empty handle : nothing.
    void remove() const;

  private:
    friend class Scene;
    friend class detail::ComputeHub;
    const Effect &setValues(std::string_view name, std::array<double, 4> values, std::uint32_t count) const;
    const Effect &setBytes(std::span<const std::byte> bytes) const;
    std::shared_ptr<detail::ComputeState> state_;
};

} // namespace oro
