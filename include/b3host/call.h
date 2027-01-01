// b3host/call.h -- calls between native code and original (guest) code, in both directions.
//
//   call_guest<R>(address, args...)   native -> original: marshal C++ args into EE registers and stack, run, convert
//   call_guest_varargs<R>(address, args...)  the same for a variadic callee (default promotions applied)
//   gfn<R(Args...)>                   a 4-byte guest function pointer field, callable
//   vcall<R>(obj, vptr_off, slot, ...) a virtual call through the guest vtable of an object built by original code
//   GuestStackFrame                   guest stack memory for locals whose address original code needs
//   native_entry<Fn>                  original -> native: unpack EE registers/stack into Fn's C++ parameters
//
// The calling convention is MWCC 3.0.1b119's for the EE, established from retail asm and compile probes in
// docs/abi-mwcc-ee.md (section numbers below refer to it). In short:
//   - integer-class arguments (integers, enums, pointers, gp<T>, gfn<...>, soft-float double, u_long128, small structs,
//     addresses of struct copies) take a0-a3,t0-t3; float arguments take f12-f19; the two are numbered independently
//     (§1). 32-bit values are sign-extended to 64 bits, as MWCC callers do (§2).
//   - past 8 of a class: 8-byte stack slots from the entry sp + 0, in declaration order across both classes; a
//     u_long128 takes a 16-aligned 16-byte slot (§3).
//   - a trivially copyable struct of <= 8 bytes goes in one GPR as its memory image, except a struct holding a lone
//     float (4 bytes), which goes in an FPR: for a 4-byte struct say which with abi::lone_float<T> (§2). A larger struct
//     goes as the address of a caller-made copy (§2): call_guest puts the copy on the guest stack.
//   - a struct result of any size comes back through a hidden pointer in a0; v0 is not the pointer (§4).
//   - narrow results and parameters (bool, char, short) are truncated to their width; bool = low byte != 0 (§2, §4).
// Rejected at compile time: long double, non-trivially-copyable structs by value (MWCC passes those by address of a
// copy too, but the adapter cannot byte-copy them: pass a gp<T> to a guest copy), structs through varargs, a 4-byte
// struct without an abi::lone_float decision.
#ifndef B3HOST_CALL_H
#define B3HOST_CALL_H

#include "b3host/eediv.h"   // gen1 T39: ee_div / ee_mod for generated decomp code
#include "b3host/gp.h"

#include <array>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <unordered_map>
#include <vector>
#include <tuple>
#include <type_traits>
#include <utility>

namespace b3host {

template <class Sig> struct gfn;
struct ps2f;   // b3host/ps2f.h: the decomp's float on the host; a float-class value here (f12-f19, f0)
template <class T> class PtrArg;

namespace abi {
// For a 4-byte struct passed by value: does it hold exactly one float member? MWCC passes such a struct in an FPR and
// every other small struct in a GPR [C docs/abi-mwcc-ee.md §2, probe1:t_f1 vs t_i1]. C++ cannot inspect members, so
// each 4-byte struct used by value needs `template <> struct b3host::abi::lone_float<T> : std::true_type/false_type {};`
template <class T> struct lone_float { static constexpr int value = -1; };   // -1: undecided
}  // namespace abi

// ---- observers of chosen calls (moved here from b3host/watch.h for the direct-call gate, perfA) ----
// boot2: the boot oracle (tools/native/boot_oracle.h) and native_boot's hooks watch a few functions' calls: g_oracle_hook
// runs before (result null) and after each call of a function in g_oracle_targets (up to four at once -- movie2: the
// poll point at UpdatePort and the movie log at sceMpegIsEnd in one run). g_oracle_target is the first slot (the
// single-target form; assigning it still works).
struct CallArgs;
struct CallResult;
using OracleHook = void (*)(gaddr function, const CallArgs& args, const CallResult* result);
// (perf fast path: RouteState -- every assignment changes the dispatch generation, so a call site's kept direct / ABI
// decision follows a hook or target set at any time)
inline RouteState<OracleHook> g_oracle_hook{nullptr};
inline RouteState<gaddr> g_oracle_targets[4] = {0, 0, 0, 0};
inline RouteState<gaddr>& g_oracle_target = g_oracle_targets[0];
inline bool add_oracle_target(gaddr a) {
    for (RouteState<gaddr>& t : g_oracle_targets)
        if (t == a || t == 0) { t = a; return true; }
    return false;
}
inline bool oracle_wants(gaddr a) {
    return g_oracle_hook.get() && a != 0 && (a == g_oracle_targets[0] || a == g_oracle_targets[1] ||
                                             a == g_oracle_targets[2] || a == g_oracle_targets[3]);
}

using WatchHook = void (*)(gaddr function, const CallArgs& args, const CallResult* result);
inline constexpr gaddr kWatchLo = 0x00100000u, kWatchHi = 0x00500000u;   // the retail code range
inline RouteState<WatchHook> g_watch_hook{nullptr};             // (perf fast path: RouteState, as the oracle's)
// The watched addresses: one bit per 4-byte code address in [kWatchLo, kWatchHi). A set bit changes a call's route
// (a watched call goes by the ABI, where the hook sees it), so the bits' only writers -- reset() and set() -- change
// the dispatch generation, as RowFlag's and RouteState's do: no write of them can leave a call site's kept decision
// stale. The owner (gameview, native_boot) keeps the object; g_watch_bits points at it.
class WatchBits {
public:
    static constexpr std::size_t kWords = ((kWatchHi - kWatchLo) >> 2) / 64 + 1;
    WatchBits() = default;
    WatchBits(const WatchBits&) = delete;
    WatchBits& operator=(const WatchBits&) = delete;
    void reset(bool all) { w_.assign(kWords, all ? ~std::uint64_t{0} : 0); dispatch_changed(); }   // every bit, or none
    void set(gaddr a) {   // (an address outside the range or not word-aligned: no bit)
        if (w_.empty() || a < kWatchLo || a >= kWatchHi || (a & 3u)) return;
        const std::uint32_t i = (a - kWatchLo) >> 2;
        w_[i >> 6] |= std::uint64_t(1) << (i & 63);
        dispatch_changed();
    }
    bool empty() const { return w_.empty(); }
    bool test(gaddr a) const {
        const std::uint32_t i = (a - kWatchLo) >> 2;
        return ((w_[i >> 6] >> (i & 63)) & 1u) != 0;
    }
private:
    std::vector<std::uint64_t> w_;
};
inline RouteState<const WatchBits*> g_watch_bits{nullptr};   // (perf fast path: the bits behind it are WatchBits')
// perf (item 4): the functions whose definitions report their own calls to the watch hook (decomp2host's prologue,
// config/native_watch.txt; b3port/native_watch.h). watch.h registers the generated list at start (a TU that sees it);
// a direct call reaches such a function's prologue, so being watched does not keep its calls on the ABI path.
inline RouteState<const gaddr*> g_self_watch{nullptr};   // (0-terminated)
inline bool self_watched(gaddr a) {
    for (const gaddr* p = g_self_watch.get(); p && *p; ++p)
        if (*p == a) return true;
    return false;
}

inline bool watch_bit(gaddr a) { return g_watch_bits.get()->test(a); }

namespace native_chain {   // the native call chain (crash reports, hook_route): b3host/native_backend.h
inline constexpr unsigned kMax = 256;
inline thread_local gaddr t_chain[kMax];
inline thread_local unsigned t_depth = 0;
struct Scope {
    explicit Scope(gaddr a) { if (t_depth < kMax) t_chain[t_depth] = a; ++t_depth; }
    ~Scope() { --t_depth; }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};
}  // namespace native_chain

// ---- guest stack frames ----
// Allocates `bytes` below the current guest sp (aligned down to `align`) and moves sp there, so original code called
// meanwhile neither overwrites nor sees it as free; the destructor restores sp. Frames must nest (LIFO).
class GuestStackFrame {
public:
    explicit GuestStackFrame(std::uint32_t bytes, std::uint32_t align = 16)
        : saved_(backend().stack_pointer()), base_((saved_ - bytes) & ~(align - 1u)) {
        backend().set_stack_pointer(base_);
    }
    ~GuestStackFrame() { backend().set_stack_pointer(saved_); }
    GuestStackFrame(const GuestStackFrame&) = delete;
    GuestStackFrame& operator=(const GuestStackFrame&) = delete;
    gaddr addr() const { return base_; }
    template <class T> gp<T> as() const { return gp<T>::from_raw(base_); }
private:
    gaddr saved_;
    gaddr base_;
};
// boot2 (decomp2host T31): a local moved onto the guest stack is constructed there as its declaration would construct it
// -- default-initialisation (a user constructor runs; a trivial type keeps the bytes it finds, as an uninitialised
// local does) -- and not merely given an address (func_003EF920's local: its constructor zeroes field_3C, which the
// function then tests; a bare reference read an earlier frame's bytes there and dereferenced them)
// perfA (batch A, 2026-12-17): a guest-stack local's storage is zeroed before it is constructed, so a field or pad its
// constructor leaves unwritten reads 0 -- not whatever older frames, canaries or windows left there (the guest stack's
// history, which differed by host compiler: CB3Im3dVertex's pad into the scrape packets, 0xB3B3B3B3 against 0)
template <class T> inline T* construct(gaddr a) {
    void* p = host_pointer(a, static_cast<std::uint32_t>(sizeof(T)));
    std::memset(p, 0, sizeof(T));
    return ::new (p) T;
}
template <class T, std::size_t N> inline T (*construct_array(gaddr a))[N] {
    T* p = static_cast<T*>(host_pointer(a, static_cast<std::uint32_t>(sizeof(T) * N)));
    std::memset(static_cast<void*>(p), 0, sizeof(T) * N);   // perfA: zeroed first (construct above)
    std::uninitialized_default_construct_n(p, N);
    return reinterpret_cast<T (*)[N]>(p);
}

// gen1 (T31 audit): a local moved onto the guest stack with the declaration's own lifetime. The holder owns the guest
// frame (the guest sp moves down for its scope), constructs T there as the declaration would -- default-initialised
// (`T x;`), from its initialiser (`T x = e;`: copy_init, `T x = {a, b};`: brace_init, `T x(a, b);`: direct) -- and
// destroys it when the scope ends, before the frame gives the stack back: destructors at scope exit, a loop body's
// local constructed and destroyed per iteration, early returns, exceptions. Arrays: each element default-initialised,
// destroyed in reverse order.
// gen1 T40: a function-local static the decomp annotates with its guest object and guard
// (`static CGtV2d sScale(1.0f, 0.9f); // D_004B7300 (guard D_004E26C0)`, func_0019DD00): the guest object itself,
// constructed in place the first time its guard byte is zero, then the guard set to 1 -- retail's sequence
// [C func_0019DD00 0x19E4F4: swc1 x, D_004B7300; swc1 y, D_004B7304; sb 1, D_004E26C0]. The initialiser is a callable,
// run once (as a C++ static's). No destructor is registered (the decomp's annotated statics are trivially destructible).
template <class T, class F>
T& guest_static(gaddr object, gaddr guard, F&& init) {
    static_assert(std::is_trivially_destructible_v<T>, "guest_static: a static with a destructor needs its registration");
    auto* g = static_cast<std::uint8_t*>(host_pointer(guard, 1));
    T* p = static_cast<T*>(host_pointer(object, static_cast<std::uint32_t>(sizeof(T))));
    if (*g == 0) {
        ::new (static_cast<void*>(p)) T(init());
        *g = 1;
    }
    return *p;
}
// A guest callee given the local's address may fill more than the decomp's view of T declares (views keep only the fields
// a function touches): native builds (-DB3_BOUNCE_CANARY=1) keep kLocalCanary bytes of a fixed pattern above the object
// and a change is fatal when the scope ends, as for ptr_arg's bounce windows (else the writes land on older guest frames)
#ifndef B3_BOUNCE_CANARY
#define B3_BOUNCE_CANARY 0
#endif
inline constexpr std::uint32_t kLocalCanary = B3_BOUNCE_CANARY ? 64 : 0;
namespace detail {
inline void local_canary_set(void* p) { if (kLocalCanary) std::memset(p, 0xB3, kLocalCanary); }
inline void local_canary_check(const void* p, gaddr a, std::size_t size) {
    if (!kLocalCanary) return;
    const auto* c = static_cast<const std::uint8_t*>(p);
    if (canary_intact(c, kLocalCanary)) return;   // perfwin: the usual case in 8-byte compares
    for (std::uint32_t k = 0; k < kLocalCanary; ++k)
        if (c[k] != 0xB3) {
            char m[200];
            std::snprintf(m, sizeof m, "b3host: a guest callee wrote past a T31 guest-stack local (guest %08X, %zu bytes; "
                          "byte +%u past it): the decomp's view of the local's type is smaller than what the callee fills",
                          a, size, k);
            if (!std::uncaught_exceptions()) fatal(m);
            return;
        }
}
}  // namespace detail
struct copy_init_t {};
struct brace_init_t {};
inline constexpr copy_init_t copy_init{};
inline constexpr brace_init_t brace_init{};
// online 1: Slack bytes after the object that a callee may write without tripping the canary (a decomp struct whose view is
// smaller than what the callee fills: func_0045D0B0's 6-byte date that func_00436460 fills with 12)
template <class T, std::size_t Slack = 0>
class GuestLocal {
public:
    using U = std::remove_cv_t<T>;
    GuestLocal() : frame_(sizeof(U) + Slack + kLocalCanary, alignof(U) > 16 ? alignof(U) : 16), p_(::new (host()) U) { guard(); }
    template <class A> GuestLocal(copy_init_t, A&& a)
        : frame_(sizeof(U) + Slack + kLocalCanary, alignof(U) > 16 ? alignof(U) : 16), p_(::new (host()) U(static_cast<A&&>(a))) { guard(); }
    template <class... A> GuestLocal(brace_init_t, A&&... a)
        : frame_(sizeof(U) + Slack + kLocalCanary, alignof(U) > 16 ? alignof(U) : 16), p_(::new (host()) U{static_cast<A&&>(a)...}) { guard(); }
    template <class A0, class... A> requires(!std::is_same_v<std::remove_cvref_t<A0>, copy_init_t> &&
                                             !std::is_same_v<std::remove_cvref_t<A0>, brace_init_t>)
    explicit GuestLocal(A0&& a0, A&&... a)
        : frame_(sizeof(U) + Slack + kLocalCanary, alignof(U) > 16 ? alignof(U) : 16), p_(::new (host()) U(static_cast<A0&&>(a0), static_cast<A&&>(a)...)) { guard(); }
    ~GuestLocal() noexcept(false) {
        if constexpr (!std::is_trivially_destructible_v<U>) p_->~U();
        detail::local_canary_check(reinterpret_cast<const std::uint8_t*>(p_) + sizeof(U) + Slack, frame_.addr(), sizeof(U) + Slack);
    }
    GuestLocal(const GuestLocal&) = delete;
    GuestLocal& operator=(const GuestLocal&) = delete;
    T& operator*() const { return *p_; }
    gaddr addr() const { return frame_.addr(); }
private:
    void* host() {   // perfA: the object's storage zeroed before it is constructed (construct above); online 1: Slack after it
        void* p = host_pointer(frame_.addr(), static_cast<std::uint32_t>(sizeof(U) + Slack + kLocalCanary));
        std::memset(p, 0, sizeof(U));
        return p;
    }
    void guard() {
        if constexpr (Slack != 0) std::memset(reinterpret_cast<std::uint8_t*>(p_) + sizeof(U), 0, Slack);
        detail::local_canary_set(reinterpret_cast<std::uint8_t*>(p_) + sizeof(U) + Slack);
    }
    GuestStackFrame frame_;
    U* p_;
};
// gen1: Slack bytes after the array that a callee may write without tripping the canary -- a sprintf into a buffer
// that retail overflows too (func_003B78D0's "%d/" into char[4]: its NUL lands in the next stack slot on the EE)
template <class T, std::size_t N, std::size_t Slack = 0>
class GuestLocalArray {
public:
    using U = std::remove_cv_t<T>;
    GuestLocalArray() : frame_(sizeof(U) * N + Slack + kLocalCanary, alignof(U) > 16 ? alignof(U) : 16),
        p_(static_cast<U*>(host_pointer(frame_.addr(), static_cast<std::uint32_t>(sizeof(U) * N + Slack + kLocalCanary)))) {
        std::memset(static_cast<void*>(p_), 0, sizeof(U) * N);   // perfA: zeroed first (construct above)
        std::uninitialized_default_construct_n(p_, N);
        if constexpr (Slack != 0) std::memset(reinterpret_cast<std::uint8_t*>(p_ + N), 0, Slack);
        detail::local_canary_set(reinterpret_cast<std::uint8_t*>(p_ + N) + Slack);
    }
    ~GuestLocalArray() noexcept(false) {
        if constexpr (!std::is_trivially_destructible_v<U>)
            for (std::size_t i = N; i-- > 0;) p_[i].~U();
        detail::local_canary_check(reinterpret_cast<const std::uint8_t*>(p_ + N) + Slack, frame_.addr(), sizeof(U) * N + Slack);
    }
    GuestLocalArray(const GuestLocalArray&) = delete;
    GuestLocalArray& operator=(const GuestLocalArray&) = delete;
    T (&operator*() const)[N] { return *reinterpret_cast<T (*)[N]>(p_); }
    gaddr addr() const { return frame_.addr(); }
private:
    GuestStackFrame frame_;
    U* p_;
};

namespace detail {
template <class T> struct is_gp : std::false_type {};
template <class T> struct is_gp<gp<T>> : std::true_type {};
template <class T> struct is_gfn : std::false_type {};
template <class S> struct is_gfn<gfn<S>> : std::true_type {};

template <class T> struct is_ptrarg : std::false_type {};
template <class T> struct is_ptrarg<PtrArg<T>> : std::true_type {};

template <class T> using bare = std::remove_cv_t<std::remove_reference_t<T>>;

// float and ps2f (4 bytes, a float's bits) are the float class [C §1, §2].
template <class D> constexpr bool is_float_like = std::is_same_v<D, float> || std::is_same_v<D, ps2f>;

// A struct passed by value in the sense of §2 (not a type the adapter treats as a scalar).
template <class D> constexpr bool is_value_struct =
    std::is_class_v<D> && !std::is_same_v<D, u_long128> && !is_gp<D>::value && !is_gfn<D>::value &&
    !std::is_same_v<D, ps2f> && !is_ptrarg<D>::value;

enum class Cls : std::uint8_t { Gpr, Fpr, Gpr128 };
struct ArgKind {
    Cls cls = Cls::Gpr;
    bool indirect = false;     // passed as the address of a copy (struct > 8 bytes)
    std::uint32_t size = 0;    // bytes of the copy (indirect only)
};

template <class D>
constexpr ArgKind kind_of() {
    if constexpr (is_float_like<D>) return {Cls::Fpr, false, 0};
    else if constexpr (std::is_same_v<D, long double>) static_assert(!sizeof(D), "long double has no EE equivalent");
    else if constexpr (std::is_same_v<D, double>) return {Cls::Gpr, false, 0};          // soft-float bits [C §2]
    else if constexpr (std::is_same_v<D, u_long128>) return {Cls::Gpr128, false, 0};   // [C §2]
    else if constexpr (is_gp<D>::value || is_gfn<D>::value || is_ptrarg<D>::value || std::is_pointer_v<D> ||
                       std::is_null_pointer_v<D> || std::is_enum_v<D>) return {Cls::Gpr, false, 0};
    else if constexpr (std::is_integral_v<D>) {
        static_assert(sizeof(D) <= 8, "integer argument wider than a GPR");
        return {Cls::Gpr, false, 0};
    } else if constexpr (is_value_struct<D>) {
        static_assert(std::is_trivially_copyable_v<D>,
                      "struct by value that is not trivially copyable: MWCC passes it by address of a copy [C "
                      "docs/abi-mwcc-ee.md §2], but the adapter cannot byte-copy it; pass a gp<T> to a guest copy");
        static_assert(alignof(D) <= 16, "struct alignment above 16 is not established (docs/abi-mwcc-ee.md §7)");
        if constexpr (sizeof(D) > 8) return {Cls::Gpr, true, static_cast<std::uint32_t>(sizeof(D))};   // [C §2]
        else if constexpr (sizeof(D) == 4) {
            static_assert(abi::lone_float<D>::value != -1,
                          "4-byte struct by value: specialise b3host::abi::lone_float<T> (true if its only member is "
                          "a float: MWCC passes it in an FPR; false otherwise: a GPR) [C docs/abi-mwcc-ee.md §2]");
            return {abi::lone_float<D>::value ? Cls::Fpr : Cls::Gpr, false, 0};
        } else return {Cls::Gpr, false, 0};
    } else static_assert(!sizeof(D), "argument type not supported by the EE call marshalling");
}

// Where one argument lives.
enum class Where : std::uint8_t { Gpr, Fpr, Stack };
struct Slot {
    ArgKind kind{};
    Where where = Where::Gpr;
    std::uint32_t index = 0;        // register number within its class (Gpr: 0 = a0, Fpr: 0 = f12)
    std::uint32_t offset = 0;       // Stack: byte offset from the entry sp
    std::uint32_t copy_offset = 0;  // indirect: offset of the copy in call_guest's frame
};

constexpr std::uint32_t align_up(std::uint32_t v, std::uint32_t a) { return (v + a - 1) & ~(a - 1); }

// The layout of one call, computed at compile time. `Hidden`: a struct result, whose pointer takes a0 [C §4];
// `RetSize`: its size (for the frame).
template <bool Hidden, std::uint32_t RetSize, class... A>
struct Plan {
    static constexpr std::size_t N = sizeof...(A);
    struct Layout {
        std::array<Slot, N> slots{};
        std::uint32_t n_gpr = 0, n_fpr = 0;
        std::uint32_t stack_bytes = 0;   // outgoing stack argument area
        std::uint32_t result_offset = 0; // hidden result slot in the frame
        std::uint32_t frame_bytes = 0;   // everything call_guest allocates on the guest stack
    };
    static constexpr Layout compute() {
        Layout l;
        const ArgKind kinds[N + 1] = {kind_of<A>()..., ArgKind{}};
        std::uint32_t gi = Hidden ? 1 : 0, fi = 0, so = 0;
        for (std::size_t i = 0; i < N; ++i) {
            Slot& s = l.slots[i];
            s.kind = kinds[i];
            if (s.kind.cls == Cls::Fpr) {
                if (fi < 8) { s.where = Where::Fpr; s.index = fi++; continue; }
            } else if (gi < 8) { s.where = Where::Gpr; s.index = gi++; continue; }
            // [C §3] 8-byte slots in declaration order; a quadword is 16-aligned and 16 bytes
            if (s.kind.cls == Cls::Gpr128) so = align_up(so, 16);
            s.where = Where::Stack;
            s.offset = so;
            so += s.kind.cls == Cls::Gpr128 ? 16 : 8;
        }
        l.n_gpr = gi;
        l.n_fpr = fi;
        l.stack_bytes = so;
        std::uint32_t at = align_up(so, 16);
        for (std::size_t i = 0; i < N; ++i)
            if (l.slots[i].kind.indirect) { l.slots[i].copy_offset = at; at = align_up(at + l.slots[i].kind.size, 16); }
        if (Hidden) { l.result_offset = at; at = align_up(at + RetSize, 16); }
        l.frame_bytes = at;
        return l;
    }
    static constexpr Layout layout = compute();
};

inline std::uint64_t sext32(std::uint32_t v) {
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(v)));
}
inline u_long128 gpr64(std::uint64_t v) {
    return make_u128(static_cast<std::uint32_t>(v), static_cast<std::uint32_t>(v >> 32), 0, 0);
}
inline std::uint64_t low64(const u_long128& q) { return q.w[0] | (static_cast<std::uint64_t>(q.w[1]) << 32); }

// The register image of a scalar or small-struct argument: integer class as a 64-bit value (32-bit values
// sign-extended [C §2]), float class as 32 raw bits (in the low word).
template <class D>
inline std::uint64_t image_of(const D& v) {
    if constexpr (is_float_like<D>) return std::bit_cast<std::uint32_t>(v);
    else if constexpr (std::is_same_v<D, double>) return std::bit_cast<std::uint64_t>(v);
    else if constexpr (is_gp<D>::value || is_gfn<D>::value || is_ptrarg<D>::value) return sext32(v.raw);
    else if constexpr (std::is_pointer_v<D> || std::is_null_pointer_v<D>) return sext32(guest_address(v));
    else if constexpr (std::is_enum_v<D>) return image_of(static_cast<std::underlying_type_t<D>>(v));
    else if constexpr (std::is_same_v<D, bool>) return v ? 1u : 0u;
    else if constexpr (std::is_integral_v<D>) {
        if constexpr (sizeof(D) == 8) return static_cast<std::uint64_t>(v);
        else if constexpr (std::is_signed_v<D>) return static_cast<std::uint64_t>(static_cast<std::int64_t>(v));
        else return sext32(static_cast<std::uint32_t>(v));   // unsigned 32-bit: sign-extended like `lw` [C §2]
    } else {                                                  // small struct: its memory image, sign-extended
        static_assert(is_value_struct<D> && sizeof(D) <= 8);
        std::uint64_t r = 0;
        std::memcpy(&r, &v, sizeof(D));
        if constexpr (sizeof(D) < 8) {
            constexpr int sh = 64 - 8 * static_cast<int>(sizeof(D));
            r = static_cast<std::uint64_t>(static_cast<std::int64_t>(r << sh) >> sh);
        }
        return r;
    }
}

// The inverse: a C++ value from its register image.
template <class D>
inline D from_image(std::uint64_t b) {
    if constexpr (is_float_like<D>) return std::bit_cast<D>(static_cast<std::uint32_t>(b));
    else if constexpr (std::is_same_v<D, double>) return std::bit_cast<double>(b);
    else if constexpr (is_gp<D>::value || is_gfn<D>::value) { D p; p.raw = static_cast<gaddr>(b); return p; }
    // modsec: the whole pointee must lie in one window (its size when the type is complete; a mod's b3.call or set_arg
    // gives any value here), not only its first byte
    else if constexpr (std::is_pointer_v<D>)
        return static_cast<D>(guest_to_host_checked(static_cast<gaddr>(b), deref_size<std::remove_cv_t<std::remove_pointer_t<D>>>()));
    else if constexpr (std::is_enum_v<D>) return static_cast<D>(from_image<std::underlying_type_t<D>>(b));
    else if constexpr (std::is_same_v<D, bool>) return (b & 0xFFu) != 0;   // masked to the low byte [C §2, §4]
    else if constexpr (std::is_integral_v<D>) return static_cast<D>(b);    // truncation = the callee's andi/extend
    else {
        D v;
        std::memcpy(&v, &b, sizeof(D));
        return v;
    }
}

// Writes argument `v` (slot `s`) into the register image `a` or the frame at `base`.
template <class D>
inline void put(CallArgs& a, gaddr base, const Slot& s, const D& v) {
    if constexpr (std::is_same_v<D, u_long128>) {
        if (s.where == Where::Gpr) a.gpr[s.index] = v;
        else store<u_long128>(base + s.offset, v);
    } else {
        std::uint64_t img;
        if constexpr (is_value_struct<D> && (sizeof(D) > 8)) {
            const gaddr copy = base + s.copy_offset;
            store<D>(copy, v);             // the caller-made copy [C §2]
            img = sext32(copy);
        } else {
            img = image_of(v);
        }
        if (s.where == Where::Gpr) a.gpr[s.index] = gpr64(img);
        else if (s.where == Where::Fpr) a.fpr[s.index] = static_cast<std::uint32_t>(img);
        else if (s.kind.cls == Cls::Fpr) store<std::uint32_t>(base + s.offset, static_cast<std::uint32_t>(img)); // sw [C §3]
        else store<std::uint64_t>(base + s.offset, img);                                                       // sd [C §3]
    }
}

// Reads argument slot `s` of type D from an entry image (the inverse of put).
template <class D>
inline D get(const CallArgs& a, const Slot& s) {
    if constexpr (std::is_same_v<D, u_long128>) {
        return s.where == Where::Gpr ? a.gpr[s.index] : load<u_long128>(a.sp + s.offset);
    } else {
        std::uint64_t img;
        if (s.where == Where::Gpr) img = low64(a.gpr[s.index]);
        else if (s.where == Where::Fpr) img = a.fpr[s.index];
        else if (s.kind.cls == Cls::Fpr) img = load<std::uint32_t>(a.sp + s.offset);
        else img = load<std::uint64_t>(a.sp + s.offset);
        if constexpr (is_value_struct<D> && (sizeof(D) > 8)) return load<D>(static_cast<gaddr>(img));
        else return from_image<D>(img);
    }
}

// A struct result (not a reference to one: that is a pointer in v0).
template <class R> constexpr bool returns_indirect = !std::is_reference_v<R> && is_value_struct<bare<R>>;
template <class R> constexpr std::uint32_t ret_size() {
    if constexpr (returns_indirect<R>) {
        static_assert(std::is_trivially_copyable_v<bare<R>>, "struct result must be trivially copyable");
        return static_cast<std::uint32_t>(sizeof(R));
    } else return 0;
}

template <class R>
inline R convert_result(const CallResult& r) {
    using D = bare<R>;
    if constexpr (std::is_void_v<D>) return;
    else if constexpr (std::is_reference_v<R>) {   // a reference result is the object's address in v0
        auto* p = static_cast<std::remove_reference_t<R>*>(
            guest_to_host_checked(static_cast<gaddr>(r.v0.w[0]), deref_size<std::remove_cv_t<std::remove_reference_t<R>>>()));
        if (!p) fatal("b3host: a guest function returned a null reference");
        return *p;
    }
    else if constexpr (is_float_like<D>) return std::bit_cast<D>(r.f0);
    else if constexpr (std::is_same_v<D, u_long128>) return r.v0;
    else if constexpr (std::is_same_v<D, long double>) static_assert(!sizeof(D), "long double has no EE equivalent");
    else return from_image<D>(low64(r.v0));
}
template <class R>
inline void store_result(CallResult& out, const R& v) {
    using D = bare<R>;
    if constexpr (std::is_reference_v<R>) out.v0 = gpr64(sext32(guest_address(&v)));
    else if constexpr (is_float_like<D>) out.f0 = std::bit_cast<std::uint32_t>(v);
    else if constexpr (std::is_same_v<D, u_long128>) out.v0 = v;
    else out.v0 = gpr64(image_of(v));
}

// The argument registers the innermost native override was entered with (set by native_entry). A call from native
// code starts from them, so registers its own arguments do not set keep the values the override was entered with,
// as on the EE, where MWCC leaves a0-t3/f12-f19 alone unless it passes something there [C port8: the decomp declares
// some C-linkage callees with fewer parameters than they take: func_00240A60 is `func_00240E90();` (retail: `j`
// with a0/a1 untouched), whose definition reads a0 and a1]. Exact while the override has made no call yet (after a
// call, retail's argument registers hold whatever the callee left: not modelled; before port8 they were zero).
inline thread_local const CallArgs* t_incoming = nullptr;
// perfA (dev, B3_DEBUG_ABI=<vblank>, set by native_play for one VBlank): each ABI call's argument registers -- which it
// set, which it passed through -- and each lazy incoming fill (host.cpp debug_abi_log)
inline bool g_debug_abi = false;
void debug_abi_log(const char* what, gaddr fn, const CallArgs& a, unsigned n_set);
// perfA (batch A, direct calls): a directly entered function has no register image; its argument registers are made
// from its canonical arguments when an ABI call inside it first needs them (fill: the registers its own arguments set,
// over its caller's incoming ones, as do_call would have laid them out). Exact for integers, floats and guest pointers;
// a host pointer (no guest address) and a struct copy's address read as 0 there [L: a pass-through register of that
// kind was a bounce window's or a call frame's address; no case is known]
struct LazyIncoming {
    void (*fill)(CallArgs&, const void* args);
    const void* args;
    const CallArgs* outer_args;          // the caller's incoming registers, whichever kind
    const LazyIncoming* outer_lazy;
    // perf (item 2): the image's storage only, constructed (zeroed: CallArgs{}) when it is first needed -- most directly
    // entered functions never ask, and a value-initialised CallArgs member zeroed 172 bytes at every direct call
    alignas(CallArgs) mutable unsigned char img_buf[sizeof(CallArgs)];
    mutable bool made = false;
    LazyIncoming(void (*f)(CallArgs&, const void*), const void* a, const CallArgs* oa, const LazyIncoming* ol)
        : fill(f), args(a), outer_args(oa), outer_lazy(ol) {}   // (img_buf left as it is: not zeroed here)
    CallArgs& img() const { return *std::launder(reinterpret_cast<CallArgs*>(img_buf)); }
};
static_assert(std::is_trivially_destructible_v<CallArgs>, "LazyIncoming constructs its CallArgs in place, never destroys it");
inline thread_local const LazyIncoming* t_lazy = nullptr;
inline const CallArgs* incoming() {
    if (const CallArgs* in = t_incoming) return in;
    const LazyIncoming* l = t_lazy;
    if (!l) return nullptr;
    if (!l->made) {
        const CallArgs* outer = l->outer_args;
        if (!outer && l->outer_lazy) {   // (materialised in its own scope's terms: swap in the outer one for the call)
            const LazyIncoming* saved = t_lazy;
            t_lazy = l->outer_lazy;
            outer = incoming();
            t_lazy = saved;
        }
        CallArgs& img = *::new (static_cast<void*>(l->img_buf)) CallArgs{};   // (as the member's old initialiser)
        if (outer) for (unsigned i = 0; i < 8; ++i) { img.gpr[i] = outer->gpr[i]; img.fpr[i] = outer->fpr[i]; }
        l->fill(img, l->args);
        l->made = true;
        if (g_debug_abi) [[unlikely]] debug_abi_log("lazy", 0, img, 8);
    }
    return &l->img();
}
struct IncomingScope {
    const CallArgs* saved;
    const LazyIncoming* saved_lazy;
    explicit IncomingScope(const CallArgs& a) : saved(t_incoming), saved_lazy(t_lazy) { t_incoming = &a; t_lazy = nullptr; }
    ~IncomingScope() { t_incoming = saved; t_lazy = saved_lazy; }
    IncomingScope(const IncomingScope&) = delete;
    IncomingScope& operator=(const IncomingScope&) = delete;
};

// One call with its register/stack image: an enabled native override at `function` runs directly and its static cost
// is reported after it returns, as its thunk would; anything else goes to the backend, which runs the original (host.h,
// NativeOverride). A self-costing override (cost 0: libm) adds its exact count itself.
// perf (row cache): dispatch with the row already found (native_override(function)'s answer: null runs the backend)
inline void dispatch_row(gaddr function, const NativeOverride* n, const CallArgs& a, CallResult& r) {
    if (n) {
        if (g_count_nested) [[unlikely]] n->nested_calls->fetch_add(1, std::memory_order_relaxed);   // perfcalls
        n->entry(a, r);
        if (n->cost != 0) b3host::add_cost(n->cost);
        return;
    }
    backend().call(function, a, r);
}
// perf (row cache, after perfcalls 2026-12-16): native_override(Addr) for a call site whose address is a constant
// (guest_fn): the row is looked up once per site and kept while the table stands (native_override_gen); `enabled` is
// still read at every call, so the answer is native_override's at that moment. Guest threads run one at a time (the
// baton); the two words are atomics so a site first used on two host threads is still well defined.
template <gaddr Addr> struct SiteRow {
    static inline std::atomic<const NativeOverride*> row{nullptr};
    static inline std::atomic<std::uint32_t> gen{0};
};
// (perf fast path: a row's switch is a RowFlag, whose every write changes the generation, so the kept answer is
// native_override(Addr) itself, `enabled` included: no load of the flag per call)
template <gaddr Addr>
[[gnu::noinline]] inline const NativeOverride* site_override_refresh(std::uint32_t g) {
    using S = SiteRow<Addr>;
    const NativeOverride* n = native_override(Addr);
    S::row.store(n, std::memory_order_relaxed);
    S::gen.store(g, std::memory_order_release);
    return n;
}
template <gaddr Addr>
inline const NativeOverride* site_override() {
    using S = SiteRow<Addr>;
    const std::uint32_t g = native_override_gen();
    if (S::gen.load(std::memory_order_acquire) == g) [[likely]] return S::row.load(std::memory_order_relaxed);
    return site_override_refresh<Addr>(g);
}
inline void dispatch(gaddr function, const CallArgs& a, CallResult& r) {
    if (const NativeOverride* n = native_override(function)) {
        if (g_count_nested) [[unlikely]] n->nested_calls->fetch_add(1, std::memory_order_relaxed);
        n->entry(a, r);
        if (n->cost != 0) b3host::add_cost(n->cost);
        return;
    }
    backend().call(function, a, r);
}

// The call itself: lay out the frame (stack arguments, struct copies, result slot), run, convert. Site: the call's
// constant address (perf row cache: site_override), 0 for an address known only at run time (dispatch).
template <class R, gaddr Site = 0, class... A>
inline R do_call(gaddr function, const A&... args) {
    using P = Plan<returns_indirect<R>, ret_size<R>(), bare<A>...>;
    constexpr const auto& L = P::layout;
    auto run = [&](gaddr base) -> R {
        CallArgs a;
        if (const CallArgs* in = incoming()) {
#if defined(__ANDROID__)
            for (unsigned i = L.n_gpr; i < 8; ++i) a.gpr[i] = in->gpr[i];
            for (unsigned i = L.n_fpr; i < 8; ++i) a.fpr[i] = in->fpr[i];
#else
            for (unsigned i = 0; i < 8; ++i) { a.gpr[i] = in->gpr[i]; a.fpr[i] = in->fpr[i]; }
#endif
        }
        a.n_gpr = L.n_gpr;
        a.n_fpr = L.n_fpr;
        a.sp = base;
        if constexpr (returns_indirect<R>) a.gpr[0] = gpr64(sext32(base + L.result_offset));   // [C §4]
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (put(a, base, L.slots[I], args), ...);
        }(std::index_sequence_for<A...>{});
        CallResult r;
        if (g_debug_abi) [[unlikely]] debug_abi_log("abi", function, a, L.n_gpr);
        if constexpr (Site != 0) dispatch_row(function, site_override<Site>(), a, r);
        else dispatch(function, a, r);
        if constexpr (returns_indirect<R>) return load<bare<R>>(base + L.result_offset);
        else return convert_result<R>(r);
    };
    if constexpr (L.frame_bytes == 0) {
        return run(backend().stack_pointer());
    } else {
        GuestStackFrame frame(L.frame_bytes);
        return run(frame.addr());
    }
}

// Default argument promotions at a variadic call [C docs/abi-mwcc-ee.md §5]: float -> double (soft, in a GPR),
// integers narrower than int -> int.
template <class T>
inline decltype(auto) promote(const T& v) {   // native2: by reference when unchanged (a PtrArg must not be copied)
    using D = bare<T>;
    static_assert(!is_value_struct<D> && !std::is_same_v<D, u_long128>,
                  "structs and quadwords through varargs are not established (docs/abi-mwcc-ee.md §7)");
    if constexpr (std::is_same_v<D, float>) return static_cast<double>(v);
    else if constexpr (std::is_integral_v<D> && sizeof(D) < sizeof(int)) return static_cast<int>(v);
    else return v;
}

template <class F> struct fn_traits;
template <class R, class... A> struct fn_traits<R (*)(A...)> {
    using result = R;
    using args = std::tuple<bare<A>...>;
};
}  // namespace detail

// native -> original. Stack arguments, struct copies and a struct result live in a guest stack frame for the call.
template <class R = void, class... A>
inline R call_guest(gaddr function, const A&... args) {
    return detail::do_call<R>(function, args...);
}

// A pointer argument for a guest callee (generated stubs wrap every pointer and reference argument in ptr_arg).
// A pointer into a guest window is passed as its guest address. A pointer to host memory (a native caller's local:
// decomp code passes `&v`, binds a `const T&` to a local, or hands over `const void *pp = &local` the way MWCC passes a
// struct copy) is passed as the address of a copy in a guest stack frame: a window of max(sizeof(T), kBounceWindow)
// bytes from the host pointer, so arrays passed as a pointer to their first element and void* / incomplete pointees
// are covered too. After the call, unless T is const, exactly the bytes the callee changed are copied back (so bytes
// past the object, read only for the window, are never written). [L: exact unless the callee keeps the pointer after
// returning or touches more than the window; either shows as a difference in a run.]
inline constexpr std::uint32_t kBounceWindow = 256;
// port8: pointers into one host object passed in the same call share one window, so the callee sees them alias as
// they do on the EE [C GetStageTrackID 0x3E9A60 passes &local, &local+6, +7, +8 to GtIDCompress__FPCc (N298; was packName40); separate copies ended
// in "guest pointer outside RAM"]. A window starts kBounceLead bytes before its host pointer (GCC builds the argument
// temporaries right to left, so &local+8 may come before &local; rounded so the window keeps host alignment mod 16) and stays open while its owner (the first PtrArg
// that needed it) lives; a later PtrArg whose bytes lie inside an open window reuses it at the same offset.
inline constexpr std::uint32_t kBounceLead = 64;
// boot2 (2026-11-06): a callee that writes past its window would lose those writes silently (the bytes past
// the window are never copied back) and scribble on the older guest stack. Each window is followed by kBounceCanary
// bytes of a fixed pattern in the same frame; the owner checks them after the call and a change is fatal (decomp1's
// case: SoundESMHigh::Update passed one 0x50-byte output of an array to a callee that fills twelve).
// Native builds only (-DB3_BOUNCE_CANARY=1: Makefile NGENFLAGS / NATIVE_FLAGS): where retail code runs on the same
// guest stack, the canary's bytes change the leftovers that code reading uninitialised stack sees (navproof14,
// 2026-11-06)
#ifndef B3_BOUNCE_CANARY
#define B3_BOUNCE_CANARY 0
#endif
inline constexpr std::uint32_t kBounceCanary = B3_BOUNCE_CANARY ? 64 : 0;
inline constexpr std::uint8_t kBounceCanaryByte = 0xB3;
namespace detail {
// lane-noise: the alignment a bounced object's guest copy keeps (PtrArg): its type's, at most 16; 16 for void and
// incomplete types (arrays of anything, structs whose view is partial)
template <class T> constexpr std::uint32_t bounce_align() {
    if constexpr (std::is_void_v<T> || !requires { alignof(T); }) return 16u;
    else return alignof(T) < 16u ? static_cast<std::uint32_t>(alignof(T)) : 16u;
}
struct BounceWindow {
    const std::uint8_t* host;
    std::uint32_t size;
    gaddr raw;
    bool write_back;   // some non-const pointer used it
    // perfA (dev): the object that opened it, and its size (B3_BOUNCE_STATS' OVERLAP kinds). No default member
    // initializers (they make the type non-trivial, see below): a brace init that leaves them out zeroes them (value-
    // initialized), and t_bounce, a thread_local, starts zeroed
    const std::uint8_t* obj;
    std::uint32_t obj_need;
};
// trivial types only: MinGW emits a duplicate TLS init function per unit for an inline thread_local with a constructor
// (bouncetls: obj / obj_need's "= nullptr" / "= 0" did, and native_boot.exe no longer linked: "multiple definition of
// TLS init function for b3host::detail::t_bounce")
static_assert(std::is_trivially_default_constructible_v<BounceWindow> && std::is_trivially_destructible_v<BounceWindow>,
              "t_bounce is an inline thread_local: MinGW needs a trivial type (no per-unit TLS init function)");
inline constexpr unsigned kMaxBounceWindows = 64;
inline thread_local BounceWindow t_bounce[kMaxBounceWindows];
inline thread_local unsigned t_bounce_n = 0;
// perfA (batch A): direct calls open in which the ABI path would have had ptr_arg windows open -- a host pointer or
// reference argument, which PtrArg bounces -- from the call until its cost is added, as the windows lived. Read with
// t_bounce_n wherever "no window open" decides something (platform_rwa.cpp: command 6's safe point), so what waits on
// windows waits exactly where it did (2026-12-17: crash's audio PCM moved when command 6 came earlier)
inline thread_local unsigned t_window_calls = 0;
inline bool windows_open() { return t_bounce_n != 0 || t_window_calls != 0; }
// perfA (audit §3.1, dev): B3_BOUNCE_STATS=1 counts every window by site, pointee, size, host stack or not (host.cpp,
// printed at exit); read once there, out of line (no C library call in a header generated units include)
bool bounce_stats();
// the pointee's name for those logs, at compile time (no RTTI: a generated unit must not reference typeinfo symbols)
template <class T> constexpr const char* type_name_of() { return __PRETTY_FUNCTION__; }
}  // namespace detail
namespace detail {
// the host function -> guest code address registry (native2; see register_code below)
inline std::unordered_map<const void*, gaddr>& code_registry() {
    static std::unordered_map<const void*, gaddr> m;
    return m;
}
}  // namespace detail
template <class T>
class PtrArg {
public:
    gaddr raw = 0;
    explicit PtrArg(T* p) : host_(const_cast<std::remove_cv_t<T>*>(p)) {
        if (try_guest_address(p, raw)) return;
        // boot1: a game function cast to a data pointer (`(unsigned char *)__ct__13CB3Im3dVertexFv`, MWCC's array
        // constructor func_00100270's ctor argument in the static initialisers [C decomp func_004D3E00]) is its guest
        // code address, never a copy of host code bytes on the guest stack
        if (const auto& m = detail::code_registry(); !m.empty()) {
            const auto it = m.find(static_cast<const void*>(host_));
            if (it != m.end()) { raw = it->second; return; }
        }
        std::uint32_t need = 1;
        if constexpr (!std::is_void_v<T> && requires { sizeof(T); }) need = static_cast<std::uint32_t>(sizeof(T));
        const auto* h = static_cast<const std::uint8_t*>(static_cast<const void*>(host_));
        // lane-noise (2026-11-11): a window's guest copy starts kBounceLead bytes before the object, so its guest address
        // is 16-aligned whatever the host address, and its frame is sized from the object alone. Both used to follow
        // the host address (a lead of kBounceLead + (h & 15), a frame 16 bytes larger then): an unaligned host local
        // moved its guest address and every guest frame of the callee with the host build's stack layout, which reached
        // kernel arguments and the dead guest stack -- read later as the stale lanes of guest-stack locals [C: two builds
        // that differ only in -fno-tree-sra, race: iSignalSema's leftover a3 0x01FFF9F8 against 0x01FFF9EC, VBlank
        // 22401: 838 words in MB 31 and the scrape packets' w lanes (CB3Im3dVertex's pad word, T31) 0xB3B3B3B3 against
        // 14.0]. A later pointer into an open window shares it (aliasing as on the EE) only when its own alignment (its
        // type's, at most 16; 16 for void and incomplete types) holds there: else it gets a window of its own (lqc2
        // needs 16-byte alignment: a CGtV4d 8 bytes after a CGtV2d in one window broke RenderSpritesTex).
        constexpr std::uint32_t kAlign = detail::bounce_align<T>();
        // perfA (batch A, 2026-12-17): no window is shared by host proximity any more. port8 let a later pointer whose
        // host bytes lay inside an open window (64 before, 256 after its object) reuse it, so the callee saw the two
        // alias; but whether two *different* host locals lie that close is the host compiler's frame layout, so the
        // number of windows -- the guest sp for everything below, the guest addresses the callee sees -- differed by
        // compiler (GetIrradiance -> IntersectLineNearest: two windows under GCC, one under clang). Pointers into one
        // object passed in one call are decomp2host's (T31 (d): that local lives on the guest stack, real aliasing);
        // B3_BOUNCE_STATS counts any pointer that still lands in an open window, whatever object it belongs to.
        if (detail::bounce_stats())
            for (unsigned k = detail::t_bounce_n; k-- > 0;) {
                const detail::BounceWindow* it = &detail::t_bounce[k];
                if (h + need > it->host && h < it->host + it->size) {
                    // OVERLAP-OBJ: inside the object that opened that window (certainly one object: an aliasing case the
                    // generator missed); OVERLAP-NEAR: only within its window's neighbouring bytes (another local, likely)
                    const bool in_obj = it->obj && h >= it->obj && h < it->obj + it->obj_need;
                    detail::note_bounce_kind(__builtin_return_address(0), in_obj ? "OVERLAP-OBJ" : "OVERLAP-NEAR", need, true, false);
                    break;
                }
            }
        std::uint32_t lead = kBounceLead;
        std::uint32_t n = (lead + (kBounceWindow > need ? kBounceWindow : need) + 15u) & ~15u;
        const std::uint32_t frame_bytes = n;
        // mac3: a pointer into the current host stack gets a window inside that stack: a local near a stack's top must
        // not be read past its end (macOS maps nothing after the block). A clamped lead keeps the host address mod 16
        // (the bounds are page-aligned)
        const detail::StackRange st = detail::thread_stack();
        if (detail::bounce_stats()) {
            constexpr bool kChar = std::is_same_v<std::remove_cv_t<T>, char> || std::is_same_v<std::remove_cv_t<T>, unsigned char> || std::is_same_v<std::remove_cv_t<T>, signed char>;
            const char* tn = "void";
            if constexpr (!std::is_void_v<T> && requires { sizeof(T); }) tn = detail::type_name_of<T>();
            else if constexpr (!std::is_void_v<T>) tn = "incomplete";
            detail::note_bounce_kind(__builtin_return_address(0), tn, std::is_void_v<T> ? 0u : need, st.hi && h >= st.lo && h + need <= st.hi, kChar);
        }
        if (st.hi && h >= st.lo && h + need <= st.hi) {
            if (static_cast<std::uint32_t>(h - st.lo) < lead) {
                n -= lead - static_cast<std::uint32_t>(h - st.lo);
                lead = static_cast<std::uint32_t>(h - st.lo);
            }
            if (static_cast<std::size_t>(st.hi - (h - lead)) < n) n = static_cast<std::uint32_t>(st.hi - (h - lead));
        }
        if (detail::bounce_guard()) {   // perfA (dev): the guard-page window (host.h)
            if (detail::t_bounce_n == detail::kMaxBounceWindows) fatal("b3host: more than 64 open ptr_arg windows");
            const char* tn = "void";
            if constexpr (!std::is_void_v<T> && requires { sizeof(T); }) tn = detail::type_name_of<T>();
            else if constexpr (!std::is_void_v<T>) tn = "incomplete";
            const gaddr w = detail::guard_open(gw_, h - lead, std::is_void_v<T> ? 0u : need, lead, n, tn, __builtin_return_address(0), kAlign);
            raw = w + lead;
            guarded_ = true;
            detail::t_bounce[detail::t_bounce_n++] = {h - lead, n, w, !std::is_const_v<T>, nullptr, 0u};
            return;
        }
        frame_.emplace(frame_bytes + kBounceCanary);   // the window at [0, n), its canary after it, the rest left as found
        base_ = h - lead;
        size_ = n;
        // mac1: snapshot first, then give the guest that snapshot. The window covers this object too (a temporary
        // next to the local), and libc++'s vector::assign sets before_'s own pointers before it copies: snapshotting
        // after the guest copy left the two differing there, and ~PtrArg "wrote back" stale pointers into before_
        // (free(): invalid size, test_nonatomic with libc++ -- Apple's library). libstdc++ sets them after copying.
        // perfwin: the snapshot and the guest bytes under the window in one block of this thread's arena (LIFO, as
        // the windows), or a heap block of its own when the arena is full
        if (detail::t_bounce_n == detail::kMaxBounceWindows) fatal("b3host: more than 64 open ptr_arg windows");
        const std::uint32_t keep = (2u * n + kBounceCanary + 15u) & ~15u;
        detail::BounceArena& ar = detail::bounce_arena();
        if (ar.base && ar.cap - ar.top >= keep) {
            mark_ = ar.top;
            before_ = ar.base + ar.top;
            ar.top += keep;
        } else {
            heap_.reset(new std::uint8_t[keep]);
            before_ = heap_.get();
        }
        std::memcpy(before_, base_, n);
        guest_under_ = before_ + n;
        // gen1 (determinism, 2026-11-07): the guest bytes under the window (and its canary), put back when it closes.
        // The window is a copy of host memory around the object (kBounceLead before, kBounceWindow in all): host stack
        // neighbours, saved registers, return addresses, heap pointers. Left on the guest stack, retail code read them
        // later as its stale stack: UpdateSuspension's wheel matrix w lanes (vu0: 0x1FFF6B0 / 0x1FFF9B8 / 0x1FFFB00 held
        // 0x000078D5... heap and 0x00005E21... PIE addresses, a new value per run, ASLR off too)
        copy_from_guest(guest_under_, frame_->addr(), n + kBounceCanary);
        copy_to_guest(frame_->addr(), before_, n);
        if constexpr (kBounceCanary != 0) {
            std::uint8_t canary[kBounceCanary ? kBounceCanary : 1];
            std::memset(canary, kBounceCanaryByte, kBounceCanary);
            copy_to_guest(frame_->addr() + n, canary, kBounceCanary);
        }
        raw = frame_->addr() + lead;
        if constexpr (kBounceCanary != 0) if (detail::g_note_bounce) detail::note_bounce_open(n, __builtin_return_address(0));   // boot2: the per-site count (native builds)
        detail::t_bounce[detail::t_bounce_n++] = {base_, n, frame_->addr(), !std::is_const_v<T>, h, need};
    }
    ~PtrArg() noexcept(false) {
        if (guarded_) { detail::guard_close(gw_, detail::t_bounce[--detail::t_bounce_n].write_back); return; }
        if (!frame_) return;
        const bool wb = detail::t_bounce[--detail::t_bounce_n].write_back;   // owners end in reverse order of construction (LIFO, as their frames)
        // perfwin: the guest bytes read in place (the guest stack is in RAM; a copy only when it is not)
        const std::uint32_t span = size_ + kBounceCanary;
        const std::uint8_t* g = static_cast<const std::uint8_t*>(host_pointer(frame_->addr(), span));
        std::unique_ptr<std::uint8_t[]> copy;
        if (!g) {
            copy.reset(new std::uint8_t[span]);
            copy_from_guest(copy.get(), frame_->addr(), span);
            g = copy.get();
        }
        if constexpr (kBounceCanary != 0) {
            const std::uint8_t* canary = g + size_;
            if (!detail::canary_intact(canary, kBounceCanary))
            for (std::uint32_t k = 0; k < kBounceCanary; ++k)
                if (canary[k] != kBounceCanaryByte) {
                    char m[200];
                    std::snprintf(m, sizeof m, "b3host: a guest callee wrote past a ptr_arg bounce window (guest %08X, %u "
                                  "bytes, host %p; byte +%u past it): the host object is larger than the window -- make "
                                  "the caller's local a guest-stack local (T27 / T31)", frame_->addr(), size_,
                                  static_cast<const void*>(base_), k);
                    if (!std::uncaught_exceptions()) fatal(m);
                    break;
                }
        }
        if (wb) {   // the bytes the callee changed, back into the host object (8 at a time where none changed)
            auto* h = const_cast<std::uint8_t*>(base_);
            std::uint32_t k = 0;
            for (; k + 8 <= size_; k += 8) {
                std::uint64_t a, b;
                std::memcpy(&a, g + k, 8);
                std::memcpy(&b, before_ + k, 8);
                if (a == b) continue;
                for (std::uint32_t j = k; j < k + 8; ++j)
                    if (g[j] != before_[j]) h[j] = g[j];
            }
            for (; k < size_; ++k)
                if (g[k] != before_[k]) h[k] = g[k];
        }
        copy_to_guest(frame_->addr(), guest_under_, span);   // gen1: no host bytes stay
        if (!heap_) detail::bounce_arena().top = mark_;
    }
    PtrArg(const PtrArg&) = delete;
    PtrArg& operator=(const PtrArg&) = delete;
private:
    std::remove_cv_t<T>* host_;
    const std::uint8_t* base_ = nullptr;
    std::uint32_t size_ = 0;
    std::optional<GuestStackFrame> frame_;
    std::uint8_t* before_ = nullptr;        // the host bytes as the window opened (size_)
    std::uint8_t* guest_under_ = nullptr;   // gen1: the guest stack bytes the window covered (size_ + kBounceCanary)
    std::uint32_t mark_ = 0;                // perfwin: the arena's top before this window (arena blocks)
    std::unique_ptr<std::uint8_t[]> heap_;  // a block of its own (the arena full)
    detail::GuardWin gw_;                   // perfA (dev): the guard-page window
    bool guarded_ = false;
};
template <class T> inline PtrArg<T> ptr_arg(T* p) { return PtrArg<T>(p); }

// A struct parameter by value of a generated wrapper (decomp2host), from its integer-class register image
// [C docs/abi-mwcc-ee.md §2]: > 8 bytes, the address of the caller's copy; <= 8 bytes, the memory image itself.
// A 4-byte struct may instead be a lone float in an FPR (§2): not decidable here, so refused.
template <class T>
inline T by_value(std::uint64_t image) {
    if constexpr (detail::is_gfn<T>::value) {
        return T::from_raw(static_cast<gaddr>(image));   // native2: a guest function pointer typedef (T14), 4 bytes
    } else {
    // native2: a 4-byte struct is taken from the GPR when decomp2host decided it is not a lone float (lone_float == 0)
    static_assert(sizeof(T) != 4 || abi::lone_float<T>::value == 0,
                  "by_value: a 4-byte struct may be a lone float (FPR), see abi::lone_float");
    if constexpr (sizeof(T) > 8) {
        return load<T>(static_cast<gaddr>(image));
    } else {
        T v;
        std::memcpy(&v, &image, sizeof(T));
        return v;
    }
    }
}

// ---- guest code addresses of host functions (native2) ----
// Decomp code hands game functions to guest code as values: qsort comparators, CGt2dObject render callbacks
// (`mpRenderCallback = &_Render`), FSM tables. On the host such a value is a host function pointer: the call stub
// of a guest function (decomp2host registers each free / static stub with its guest address), guest_fn<..>::call of a
// C name (registered on first instantiation), or a kept native definition (registered beside its wrapper). Handing an
// unregistered host function to guest code is fatal (with its host address), never a guess.
inline bool register_code(const void* host, gaddr guest) {
    detail::code_registry().emplace(host, guest);
    return true;
}
inline gaddr code_address_of(const void* host_function) {   // declared in gp.h (icast)
    if (host_function == nullptr) return 0;
    const auto& m = detail::code_registry();
    const auto it = m.find(host_function);
    if (it == m.end()) fatal("b3host: a host function with no guest code address cast to an integer");
    return it->second;
}
template <class F> requires std::is_function_v<F>
inline gaddr code_address(F* f) {
    if (f == nullptr) return 0;
    const auto& m = detail::code_registry();
    const auto it = m.find(reinterpret_cast<const void*>(f));
    if (it == m.end()) fatal("b3host: a host function with no guest code address handed to guest code");
    return it->second;
}

// One argument of a generated call stub, by the callee's declared parameter type P (decltype of the stub's
// parameter): pointers and references go through ptr_arg (a reference is its object's address [C abi-mwcc-ee.md
// §2]), everything else by value as call_guest marshals it. A host function pointer cannot be handed to guest code.
template <class P, class V>
inline decltype(auto) stub_arg(V& v) {
    using D = std::remove_reference_t<P>;
    if constexpr (std::is_pointer_v<D> && std::is_function_v<std::remove_pointer_t<D>>)
        return static_cast<std::uint32_t>(code_address(static_cast<D>(v)));   // native2: its guest code address (above)
    else if constexpr (std::is_reference_v<P>) return PtrArg<std::remove_reference_t<P>>(&v);
    else if constexpr (std::is_pointer_v<D>) return PtrArg<std::remove_pointer_t<D>>(v);
    else return static_cast<const D&>(v);
}

// perf-argorder: Seq{a, b, c}(f) evaluates a, b, c in that order -- a braced list is sequenced left to right, even
// when it calls a constructor -- and then calls f(a, b, c) with each one's value category kept. The generator
// (tools/decomp2host/argorder.py) writes a guest call's side-effecting arguments into one, last argument first (the
// order GCC's builds -- the validated ones -- used), so both compilers evaluate them alike. Everything stays one
// full-expression: a temporary an argument refers to lives until the call returns, and a call returning a reference
// still returns it. An lvalue argument is bound, not copied: its value is read when f is called, after every element's
// side effects (MWCC's order for its plain arguments: retail 0x3A5228 calls func_003D0B60, then loads a110[i]).
template <class... A> struct Seq {
    std::tuple<A&&...> t;
    template <class... B> Seq(B&&... b) : t(static_cast<B&&>(b)...) {}
    template <class F> decltype(auto) operator()(F&& f) && { return std::apply(static_cast<F&&>(f), std::move(t)); }
};
template <class... B> Seq(B&&...) -> Seq<B...>;
namespace detail {
// perfA (batch A, 2026-12-18): the arguments' conversions (stub_arg: a ptr_arg window each for a host pointer) in a
// defined order, left to right. As function arguments their order was the compiler's (GCC right to left, clang left
// to right), and each window takes the guest stack below the one before: the two windows of 0x30A130 -> 0x242E00
// swapped addresses between GCC and clang (a pass-through register PollSema then carried into the call trace).
// A braced initialiser is evaluated in order [C++ dcl.init.aggr]; each member is initialised from its prvalue in
// place (no copy: PtrArg cannot be copied or moved).
template <class... T> struct Ordered;
template <> struct Ordered<> {};
}  // namespace detail
template <class R, class... A> inline R call_guest_varargs(gaddr function, const A&... args);   // (below)
namespace detail {
template <class T, class... Rest> struct Ordered<T, Rest...> { T head; Ordered<Rest...> tail; };
template <std::size_t I, class T, class... Rest>
constexpr decltype(auto) oget(Ordered<T, Rest...>& o) {
    if constexpr (I == 0) return static_cast<T&>(o.head);
    else return oget<I - 1>(o.tail);
}
template <class... A> requires(sizeof...(A) == 0) inline Ordered<> ordered_args() { return {}; }
template <class A0, class... A, class V0, class... V>
inline Ordered<decltype(stub_arg<A0>(std::declval<V0&>())), decltype(stub_arg<A>(std::declval<V&>()))...> ordered_args(V0& v0, V&... v) {
    return {stub_arg<A0>(v0), ordered_args<A...>(v...)};
}
// call_guest / call_guest_varargs with the converted arguments in that order
template <class R, bool Var, gaddr Site = 0, class O, std::size_t... I>
inline R call_ordered(gaddr f, O& o, std::index_sequence<I...>) {
    if constexpr (Var) return call_guest_varargs<R>(f, oget<I>(o)...);
    else if constexpr (Site != 0) return do_call<R, Site>(f, oget<I>(o)...);   // (perf row cache: the site's row)
    else return call_guest<R>(f, oget<I>(o)...);
}
}  // namespace detail

// ---- perfA (architecture audit §3.1, batch A): direct calls between generated functions ----
// A call to a game function another unit defines used to go through the guest ABI every time: the MIPS register image,
// a guest frame for stack arguments / struct copies / the result, host pointers bounced through ptr_arg windows, the
// table lookup, native_entry unpacking it again. Each generated function now also has a direct entry (decomp2host:
// b3direct_ADDR next to its b3gen_ADDR wrapper, in the same unit), whose parameters are the canonical classes of its
// wrapper's: P a host pointer (also a struct > 8 bytes by value: the address of the caller's copy), G the same where the
// definition lets the pointer escape (stores it, casts it, passes it on, returns it: it must then be a guest address),
// I a 64-bit register image (image_of / from_image: the ABI's conversions, so truncation and sign extension are
// exactly the round trip's), F a float's bits, Q a 128-bit GPR; ':' and the result's class (V none). A struct result
// is the hidden pointer, the first P. The table row carries the entry and the plan's exact code (plan_code: 3 bits a
// class, no hash), and DirectCall<R, A...>::call(addr, args) calls it when
//   - the caller's own declared signature has the same plan (a unit that declares a callee differently -- fewer
//     parameters, an int for a pointer -- keeps the ABI, as MWCC marshals each side by its own declaration);
//   - the row's top entry is still its generated one (no hook layer above it: mods, scripts, the port's wrappers, a
//     switch-off; the hook table changes `entry`, never `generated`), and no watch / oracle observer wants the address;
//   - every G argument is a guest address (or null): else this call takes the ABI, window and all, as before.
// Same cost reported at the same point (after the callee returns), the native chain pushed, the incoming registers
// lazily available (LazyIncoming above). B3_DIRECT_CALLS=0 compiles the ABI-only form (the reference); at run time
// B3_DIRECT=0 sends every call through the ABI, B3_DIRECT_MIX=<seed> a pseudo-random half of the addresses (the
// mixed-gate check: a function entered either way must give the same game).
#ifndef B3_DIRECT_CALLS
#define B3_DIRECT_CALLS 1
#endif
template <std::size_t N>
struct plan_str {   // a plan as a template argument ("PGIF:V")
    char s[N]{};
    constexpr plan_str(const char (&v)[N]) { for (std::size_t i = 0; i < N; ++i) s[i] = v[i]; }
};
constexpr std::uint64_t plan_digit(char c) {
    return c == 'P' || c == 'G' ? 1u : c == 'I' ? 2u : c == 'F' ? 3u : c == 'Q' ? 4u : c == ':' ? 5u : c == 'V' ? 6u : 7u;
}
// The exact code of a plan string (G counts as P: the mask says which); 0: not codable (over 21 classes, or a class the
// direct calls do not take), so never equal to any row's
constexpr std::uint64_t plan_code(const char* p) {
    std::uint64_t v = 0;
    std::size_t n = 0;
    for (; p[n]; ++n) {
        if (n >= 21 || plan_digit(p[n]) == 7u) return 0;
        v = v * 8u + plan_digit(p[n]);
    }
    return v;
}
constexpr std::uint32_t plan_gmask(const char* p) {
    std::uint32_t m = 0;
    for (std::uint32_t i = 0; p[i] && p[i] != ':' && i < 32; ++i)
        if (p[i] == 'G') m |= 1u << i;
    return m;
}
namespace detail {
template <char C> struct canon_of { using type = std::uint64_t; };   // ('?': never called -- its plan code is 0)
template <> struct canon_of<'V'> { using type = void; };
template <> struct canon_of<'P'> { using type = const void*; };
template <> struct canon_of<'G'> { using type = const void*; };
template <> struct canon_of<'I'> { using type = std::uint64_t; };
template <> struct canon_of<'F'> { using type = float; };
template <> struct canon_of<'Q'> { using type = u_long128; };
template <char C> using canon_t = typename canon_of<C>::type;
template <plan_str S>
constexpr std::size_t plan_colon() { std::size_t i = 0; while (S.s[i] != ':') ++i; return i; }
template <plan_str S, std::size_t... I>
auto canon_fn_of(std::index_sequence<I...>) -> canon_t<S.s[plan_colon<S>() + 1]> (*)(canon_t<S.s[I]>...);
template <plan_str S> using canon_fn_t = decltype(canon_fn_of<S>(std::make_index_sequence<plan_colon<S>()>{}));

// The caller side: a declared parameter's class (a reference is its object's address)
template <class A>
constexpr char arg_class() {
    using D = bare<A>;
    if constexpr (std::is_reference_v<A>) return 'P';
    else if constexpr (std::is_pointer_v<D> && std::is_function_v<std::remove_pointer_t<D>>) return 'I';   // a code address
    else if constexpr (is_float_like<D>) return 'F';
    else if constexpr (std::is_same_v<D, u_long128>) return 'Q';
    else if constexpr (is_gp<D>::value || std::is_pointer_v<D> || std::is_null_pointer_v<D>) return 'P';
    else if constexpr (is_gfn<D>::value || std::is_enum_v<D> || std::is_integral_v<D> || std::is_same_v<D, double>) return 'I';
    else if constexpr (is_value_struct<D>) {
        if constexpr (sizeof(D) > 8) return 'P';
        else if constexpr (sizeof(D) == 4) return abi::lone_float<D>::value == 1 ? 'F' : abi::lone_float<D>::value == 0 ? 'I' : '?';
        else return 'I';
    } else return '?';
}
template <class R>
constexpr char ret_class() {
    if constexpr (std::is_void_v<R>) return 'V';
    else if constexpr (std::is_reference_v<R>) return 'P';
    else if constexpr (returns_indirect<R>) return 'V';
    else if constexpr (is_value_struct<bare<R>>) return '?';
    else return arg_class<R>();
}
template <class R, class... A>
constexpr auto plan_of() {
    std::array<char, sizeof...(A) + 4> p{};
    std::size_t i = 0;
    if constexpr (returns_indirect<R>) p[i++] = 'P';
    ((p[i++] = arg_class<A>()), ...);
    p[i++] = ':';
    p[i++] = ret_class<R>();
    return p;
}
template <class R, class... A>
inline constexpr auto kPlanOf = plan_of<R, A...>();
template <class R, class... A>
inline constexpr std::uint64_t kPlanCode = plan_code(kPlanOf<R, A...>.data());

// one argument in its canonical form (the caller's view; the class is arg_class<A>)
template <class A, class V>
inline auto to_canon(V& v) {
    using D = bare<A>;
    if constexpr (std::is_reference_v<A>) return static_cast<const void*>(&v);
    else if constexpr (std::is_pointer_v<D> && std::is_function_v<std::remove_pointer_t<D>>)
        return image_of(static_cast<std::uint32_t>(code_address(static_cast<D>(v))));
    else if constexpr (is_float_like<D>) return std::bit_cast<float>(static_cast<std::uint32_t>(image_of(static_cast<const D&>(v))));
    else if constexpr (std::is_same_v<D, u_long128>) return static_cast<const u_long128&>(v);
    else if constexpr (is_gp<D>::value) return static_cast<const void*>(v.raw ? host_pointer(v.raw, 1) : nullptr);
    else if constexpr (std::is_pointer_v<D>) return static_cast<const void*>(v);
    else if constexpr (std::is_null_pointer_v<D>) return static_cast<const void*>(nullptr);
    else if constexpr (is_value_struct<D> && sizeof(D) > 8) return static_cast<const void*>(&v);
    else if constexpr (is_value_struct<D> && sizeof(D) == 4 && abi::lone_float<D>::value == 1)
        return std::bit_cast<float>(static_cast<const D&>(v));
    else return image_of(static_cast<const D&>(v));
}
// whether the ABI path's stub_arg would bounce argument v through a ptr_arg window (a pointer or reference to memory
// outside the guest windows; not a registered host function: that is its code address)
template <class A, class V>
inline bool would_bounce(const V& v) {
    using D = bare<A>;
    if constexpr (std::is_reference_v<A>) return !in_guest_window(&v, 1);
    else if constexpr (std::is_pointer_v<D> && !std::is_function_v<std::remove_pointer_t<D>>) {
        if (v == nullptr || in_guest_window(v, 1)) return false;
        const auto* h = static_cast<const std::uint8_t*>(static_cast<const void*>(v));
        if (const StackRange st = thread_stack(); st.hi && h >= st.lo && h < st.hi) return true;   // (a local: no function)
        const auto& m = code_registry();
        return m.empty() || m.find(static_cast<const void*>(v)) == m.end();
    } else return false;
}
// perfA (dev, B3_BOUNCE_STATS): the ABI path's calls per guest callee, and how many of them opened windows (host.cpp
// prints them at exit, by address: two builds' tables must be equal -- the window / direct choice is the generator's)
// (perf, why: with the caller's plan -- its exact code and string -- host.cpp says why the call was not direct: no row,
// no direct entry, a plan mismatch, a hook, a watch / oracle / counting, a G slot or gp argument)
void note_abi_call(gaddr callee, bool windows, std::uint64_t plan, const char* plan_s);
void note_direct_call(gaddr callee);   // (perf: every direct call counted, in a -DB3_ABI_WHY build only)
// whether argument v may go direct: a guest pointer (gp) must have a host address; a G slot must hold a guest address
template <class A, class V>
inline bool canon_ok(const V& v, bool g) {
    using D = bare<A>;
    if constexpr (std::is_reference_v<A>) return !g || in_guest_window(&v, 1);
    else if constexpr (is_gp<D>::value) return v.raw == 0 || host_pointer(v.raw, 1) != nullptr;
    else if constexpr (std::is_pointer_v<D> && !std::is_function_v<std::remove_pointer_t<D>>)
        return !g || v == nullptr || in_guest_window(v, 1);
    else if constexpr (is_value_struct<D> && sizeof(D) > 8) return !g;   // a struct copy: a host address always
    else return true;
}
// the result from its canonical form
template <class R, class C>
inline R from_canon(C c) {
    using D = bare<R>;
    if constexpr (std::is_reference_v<R>) return *static_cast<D*>(const_cast<void*>(c));
    else if constexpr (is_gp<D>::value) return D::from_raw(c ? guest_address(c) : 0);
    else if constexpr (std::is_pointer_v<D>) return static_cast<D>(const_cast<void*>(c));
    else if constexpr (std::is_same_v<D, u_long128>) return c;
    else if constexpr (is_float_like<D>) return from_image<D>(std::bit_cast<std::uint32_t>(c));
    else return from_image<D>(c);
}
// LazyIncoming's fill for one call: the registers these arguments occupy, as put() writes them (stack slots aside)
template <class R, class... A>
inline void fill_incoming(CallArgs& a, const void* args) {
    // (a reference is its object's address, as stub_arg passes it: a pointer in the plan, never the struct by value)
    using P = Plan<returns_indirect<R>, ret_size<R>(), std::conditional_t<std::is_reference_v<A>, const void*, bare<A>>...>;
    constexpr const auto& L = P::layout;
    const auto& t = *static_cast<const std::tuple<const std::remove_reference_t<A>&...>*>(args);
    if constexpr (returns_indirect<R>) a.gpr[0] = gpr64(0);
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        ([&] {
            const Slot& s = L.slots[I];
            using AT = std::tuple_element_t<I, std::tuple<A...>>;
            using D = bare<AT>;
            const auto& v = std::get<I>(t);
            if (s.where == Where::Stack) return;
            if constexpr (std::is_same_v<D, u_long128>) { a.gpr[s.index] = v; return; }
            else {
                std::uint64_t img = 0;
                if constexpr (std::is_reference_v<AT>) { gaddr g = 0; try_guest_address(&v, g); img = sext32(g); }
                else if constexpr (std::is_pointer_v<D> && !std::is_function_v<std::remove_pointer_t<D>>) {
                    gaddr g = 0; try_guest_address(v, g); img = sext32(g);
                } else if constexpr (std::is_pointer_v<D>) img = image_of(static_cast<std::uint32_t>(code_address(v)));
                else if constexpr (is_value_struct<D> && sizeof(D) > 8) img = 0;
                else img = image_of(v);
                if (s.where == Where::Gpr) a.gpr[s.index] = gpr64(img);
                else a.fpr[s.index] = static_cast<std::uint32_t>(img);
            }
        }(), ...);
    }(std::index_sequence_for<A...>{});
}
struct DirectScope {   // the native chain and the lazy incoming registers of one direct call
    native_chain::Scope chain;
    LazyIncoming lazy;
    const CallArgs* saved;
    const LazyIncoming* saved_lazy;
    DirectScope(gaddr a, void (*fill)(CallArgs&, const void*), const void* args)
        : chain(a), lazy{fill, args, t_incoming, t_lazy}, saved(t_incoming), saved_lazy(t_lazy) {
        t_incoming = nullptr;
        t_lazy = &lazy;
    }
    ~DirectScope() { t_incoming = saved; t_lazy = saved_lazy; }
    DirectScope(const DirectScope&) = delete;
    DirectScope& operator=(const DirectScope&) = delete;
};
// the run-time switch (B3_DIRECT, B3_DIRECT_MIX: host.cpp reads them once)
struct DirectMode { bool on = true; std::uint32_t mix = 0; gaddr lo = 0, hi = 0; };   // (lo / hi: B3_DIRECT_RANGE)
DirectMode& direct_mode();
// perf (item 3): the switch's usual state in one inline byte, so the gate makes no out-of-line call (direct_mode(): a
// function-local static behind a guard, at every call): 1 = on, no B3_DIRECT_RANGE / B3_DIRECT_MIX (a normal run);
// 2 = anything else (direct_mode() decides); 0 = not read yet. direct_mode() sets it when it first reads the
// environment (set_native_overrides calls it, before any game code). The checks are pure: their order is free.
inline std::uint8_t g_direct_plain = 0;
inline bool direct_allowed(gaddr a) {
    if (g_count_nested) return false;
    if (g_watch_hook != nullptr && a >= kWatchLo && a < kWatchHi && watch_bit(a) && !self_watched(a)) return false;
    if (oracle_wants(a)) return false;
    if (g_direct_plain == 1) [[likely]] return true;
    const DirectMode& m = direct_mode();
    if (!m.on) return false;
    if (m.hi != 0 && (a < m.lo || a >= m.hi)) return false;   // B3_DIRECT_RANGE=<lo>-<hi>: direct only there (bisecting)
    if (m.mix != 0) {   // a fixed pseudo-random half of the addresses through the ABI
        std::uint32_t h = (a >> 2) * 0x9E3779B1u ^ m.mix;
        h ^= h >> 15; h *= 0x85EBCA6Bu; h ^= h >> 13;
        if (h & 1u) return false;
    }
    return true;
}
}  // namespace detail
// Rows with a direct entry check it against their plan at compile time (B3_NATIVE_ROW_D)
template <plan_str S, class F>
constexpr const void* direct_entry_checked(F* f) {
    static_assert(std::is_same_v<F*, detail::canon_fn_t<S>>, "decomp2host: a direct entry's type is not its plan's");
    return reinterpret_cast<const void*>(f);
}

template <class R, class... A>
struct DirectCall {
    static R call(gaddr addr, A... a) { return call_at<0>(addr, a...); }
    // perf (fast path, 2026-12-19): a site with a constant address (guest_fn) keeps its whole decision -- the row, and
    // whether this caller's plan may go direct (the plan, no hook, the gate) -- while the dispatch generation stands
    // (host.h: every write it depends on changes it); only the arguments' checks run per call. The fast path is inlined
    // into the call site; the ABI path (slow) and a decision's refresh stay out of line.
    // discard (perf item 4): the caller declares the callee void, the row returns a value (its plan differs only there:
    // a unit that ignores a result declares the function so): the direct entry is called with its own result type and the
    // result dropped, as the ABI path drops v0 for a void caller. The row's result class digit (P 1, I 2, F 3, Q 4); 0: none.
    struct Decision { const NativeOverride* n; bool direct; std::uint8_t discard = 0; };
    template <gaddr Site, std::uint64_t Code> struct SiteDecision {
        static inline std::atomic<std::uint32_t> gen{0};
        static inline std::atomic<const NativeOverride*> row{nullptr};
        static inline std::atomic<bool> direct{false};
        static inline std::atomic<std::uint8_t> discard{0};
    };
    static Decision decide(gaddr addr, std::uint64_t code) {
        const NativeOverride* n = native_override(addr);
        if (!n || code == 0 || n->entry != n->generated || !detail::direct_allowed(addr)) return {n, false};
        if (n->plan == code) return {n, true};
        if constexpr (std::is_void_v<R>) {   // (code's last digit is V; the arguments and ':' must be the same)
            const std::uint64_t d = n->plan % 8u;
            if (n->plan / 8u == code / 8u && d >= 1u && d <= 4u) return {n, true, static_cast<std::uint8_t>(d)};
        }
        return {n, false};
    }
    template <gaddr Site, std::uint64_t Code>
    [[gnu::noinline]] static Decision refresh(std::uint32_t g) {
        using S = SiteDecision<Site, Code>;
        const Decision d = decide(Site, Code);
        S::row.store(d.n, std::memory_order_relaxed);
        S::direct.store(d.direct, std::memory_order_relaxed);
        S::discard.store(d.discard, std::memory_order_relaxed);
        S::gen.store(g, std::memory_order_release);
        return d;
    }
    template <gaddr Site, std::uint64_t Code>
    [[gnu::always_inline]] static inline Decision site_decision() {
        using S = SiteDecision<Site, Code>;
        const std::uint32_t g = native_override_gen();
        if (S::gen.load(std::memory_order_acquire) == g) [[likely]]
            return {S::row.load(std::memory_order_relaxed), S::direct.load(std::memory_order_relaxed),
                    S::discard.load(std::memory_order_relaxed)};
        return refresh<Site, Code>(g);
    }
    // Site: the call's address when it is a constant (guest_fn): its decision kept per site
    template <gaddr Site>
    [[gnu::always_inline]] static inline R call_at(gaddr addr, A... a) {
#if B3_DIRECT_CALLS
        constexpr std::uint64_t kCode = detail::kPlanCode<R, A...>;
        if constexpr (kCode != 0) {
            Decision d;
            if constexpr (Site != 0) d = site_decision<Site, kCode>();
            else d = decide(addr, kCode);
            if (d.direct) [[likely]] {
                const NativeOverride* n = d.n;
                constexpr std::uint32_t h = detail::returns_indirect<R> ? 1u : 0u;
                bool ok = true;
                [&]<std::size_t... I>(std::index_sequence<I...>) {
                    ((ok = ok && detail::canon_ok<A>(a, ((n->gmask >> (I + h)) & 1u) != 0)), ...);
                }(std::index_sequence_for<A...>{});
                if (ok) {
                    if constexpr (std::is_void_v<R>)
                        if (d.discard != 0) [[unlikely]] return invoke_discard(n, addr, d.discard, a...);
                    return invoke(n, addr, a...);
                }
            }
        }
#endif
        return slow<Site>(addr, a...);
    }
    // perf (item 4): a void caller's call of a direct entry that returns a value (Decision::discard): the entry called
    // through its own type, the result dropped; otherwise as invoke's void form (out of line: rare per site)
    template <class Rt>
    static void call_discard(const NativeOverride* n, gaddr addr, A&... a) {
        bool host = false;
        [&]<std::size_t... I>(std::index_sequence<I...>) { ((host = host || detail::would_bounce<A>(a)), ...); }(std::index_sequence_for<A...>{});
        struct WindowCall {
            bool on;
            explicit WindowCall(bool h) : on(h) { if (on) ++detail::t_window_calls; }
            ~WindowCall() { if (on) --detail::t_window_calls; }
        } window_call(host);
#ifdef B3_ABI_WHY
        detail::note_direct_call(addr);
#endif
        const std::tuple<const std::remove_reference_t<A>&...> args(a...);
        using Fd = Rt (*)(detail::canon_t<detail::arg_class<A>()>...);
        const Fd f = reinterpret_cast<Fd>(const_cast<void*>(n->direct));
        {
            detail::DirectScope scope(addr, &detail::fill_incoming<R, A...>, &args);
            (void)f(detail::to_canon<A>(a)...);
        }
        if (n->cost != 0) b3host::add_cost(n->cost);
    }
    [[gnu::noinline]] static void invoke_discard(const NativeOverride* n, gaddr addr, std::uint8_t d, A&... a) {
        switch (d) {
        case 1: call_discard<detail::canon_t<'P'>>(n, addr, a...); return;
        case 2: call_discard<detail::canon_t<'I'>>(n, addr, a...); return;
        case 3: call_discard<detail::canon_t<'F'>>(n, addr, a...); return;
        default: call_discard<detail::canon_t<'Q'>>(n, addr, a...); return;
        }
    }
    // the ABI path (out of line: the fast path stays small at every site)
    template <gaddr Site>
    [[gnu::noinline]] static R slow(gaddr addr, A... a) {
        if (detail::bounce_stats()) [[unlikely]] {
            bool w = false;
            [&]<std::size_t... I>(std::index_sequence<I...>) { ((w = w || detail::would_bounce<A>(a)), ...); }(std::index_sequence_for<A...>{});
            detail::note_abi_call(addr, w, detail::kPlanCode<R, A...>, detail::kPlanOf<R, A...>.data());
        }
        auto args = detail::ordered_args<A...>(a...);
        return detail::call_ordered<R, false, Site>(addr, args, std::index_sequence_for<A...>{});
    }
    // the callee's direct entry, typed from this side's classes: equal plans are the same C++ function type
    using Ret = detail::canon_t<detail::ret_class<R>()>;
    using F = std::conditional_t<detail::returns_indirect<R>, Ret (*)(const void*, detail::canon_t<detail::arg_class<A>()>...),
                                 Ret (*)(detail::canon_t<detail::arg_class<A>()>...)>;
    // The cost is added after the callee's scope ends (chain popped, incoming registers back to the caller's), as
    // dispatch adds it after traced_entry / native_entry return: add_cost may deliver a VBlank (on_time) right there
    [[gnu::always_inline]] static inline R invoke(const NativeOverride* n, gaddr addr, A&... a) {
        // (would the ABI path have opened a window? then "windows open" from here until the cost is added)
        bool host = false;
        [&]<std::size_t... I>(std::index_sequence<I...>) { ((host = host || detail::would_bounce<A>(a)), ...); }(std::index_sequence_for<A...>{});
        struct WindowCall {
            bool on;
            explicit WindowCall(bool h) : on(h) { if (on) ++detail::t_window_calls; }
            ~WindowCall() { if (on) --detail::t_window_calls; }
        } window_call(host);
#ifdef B3_ABI_WHY
        detail::note_direct_call(addr);
#endif
        const std::tuple<const std::remove_reference_t<A>&...> args(a...);
        const F f = reinterpret_cast<F>(const_cast<void*>(n->direct));
        if constexpr (detail::returns_indirect<R>) {
            alignas(alignof(detail::bare<R>)) unsigned char buf[sizeof(detail::bare<R>)] = {};
            {
                detail::DirectScope scope(addr, &detail::fill_incoming<R, A...>, &args);
                f(static_cast<const void*>(buf), detail::to_canon<A>(a)...);
            }
            if (n->cost != 0) b3host::add_cost(n->cost);
            return std::bit_cast<detail::bare<R>>(buf);
        } else if constexpr (std::is_void_v<R>) {
            {
                detail::DirectScope scope(addr, &detail::fill_incoming<R, A...>, &args);
                f(detail::to_canon<A>(a)...);
            }
            if (n->cost != 0) b3host::add_cost(n->cost);
        } else {
            Ret c;
            {
                detail::DirectScope scope(addr, &detail::fill_incoming<R, A...>, &args);
                c = f(detail::to_canon<A>(a)...);
            }
            if (n->cost != 0) b3host::add_cost(n->cost);
            return detail::from_canon<R>(c);
        }
    }
};

// The direct entries' side (decomp2host's b3direct_ADDR): a P / G parameter arrives as a host pointer; hp gives it the
// wrapper's gp<void> interface (cast<T>() to the definition's type), hptr the result back
template <class T>
struct hview {
    T* p;
    operator T*() const { return p; }
    T* operator->() const { return p; }
    template <class U = T> requires(!std::is_void_v<U>) U& operator*() const { return *p; }
    T* get() const { return p; }
    operator gp<T>() const { return gp<T>::from_raw(p ? guest_address(p) : 0); }
};
struct hp {
    const void* p;
    template <class T> hview<T> cast() const { return {static_cast<T*>(const_cast<void*>(p))}; }
    operator const void*() const { return p; }
};
template <class T> inline const void* hptr(T* p) { return p; }
template <class T> inline const void* hptr(gp<T> g) { return g.raw ? host_pointer(g.raw, 1) : nullptr; }
inline const void* hptr(std::nullptr_t) { return nullptr; }

// A guest function called under its C name (the decomp's `extern "C" R Name__...(...)` declarations): decomp2host
// defines `#define Name (b3host::guest_fn<decltype(Name), 0xADDR>::call)` after the declaration, so every use calls
// the guest function (or its native override) with the declared parameter types.
template <class Sig, gaddr Addr> struct guest_fn;
// gen1: declared before guest_fn's variadic form uses it (defined below): a dependent call, but its arguments are
// b3host values and gaddr, so argument-dependent lookup at instantiation found nothing (B3PlayerCameraStatePlayer
// 0x447000's printf-style callee did not compile at -O2)
template <class R = void, class... A>
inline R call_guest_varargs(gaddr function, const A&... args);
template <class R, class... A, gaddr Addr>
struct guest_fn<R(A...), Addr> {
    static R call(A... a) { (void)reg; return DirectCall<R, A...>::template call_at<Addr>(Addr, a...); }   // perfA: direct when it can (perf: the site's row kept)
    static inline const bool reg = register_code(reinterpret_cast<const void*>(&call), Addr);   // native2
};
// gen1: a T18 open_array member passed to `...` (`snprintf(buf, n, fmt, t->field_17C)`, cbFormatAuthMessage 0x344E10)
// decays to its element pointer as the C array it stands for does; taken by value it was a 1-byte struct copy
// (only calls with such an argument take the forwarding path: by value, as before, a bit-field can still be passed)
namespace detail {
template <class T> struct is_open_array : std::false_type {};
template <class T> struct is_open_array<open_array<T>> : std::true_type {};
template <class... V> inline constexpr bool any_open_array = (is_open_array<std::remove_cvref_t<V>>::value || ...);
template <class T> inline T* vararg_decay(open_array<T>& x) { return x.data(); }
template <class T> inline const T* vararg_decay(const open_array<T>& x) { return x.data(); }
template <class X> inline X&& vararg_decay(X&& x) { return static_cast<X&&>(x); }
}  // namespace detail
template <class R, class... A, gaddr Addr>
struct guest_fn<R(A..., ...), Addr> {
    template <class... V> requires(!detail::any_open_array<V...>) static R call(A... a, V... v) {
        auto args = detail::ordered_args<A..., V...>(a..., v...);   // perfA: in order (detail::Ordered)
        return detail::call_ordered<R, true>(Addr, args, std::index_sequence_for<A..., V...>{});
    }
    template <class... V> requires(detail::any_open_array<V...>) static R call(A... a, V&&... v) {
        return call_decayed(a..., detail::vararg_decay(static_cast<V&&>(v))...);
    }
    template <class... W> static R call_decayed(A... a, W... w) {
        auto args = detail::ordered_args<A..., W...>(a..., w...);   // perfA: in order (detail::Ordered)
        return detail::call_ordered<R, true>(Addr, args, std::index_sequence_for<A..., W...>{});
    }
};
// native -> a variadic original (the printf family): every argument gets the default promotions, so a float named
// parameter would be passed wrongly; use call_guest for callees with named float parameters.
template <class R, class... A>
inline R call_guest_varargs(gaddr function, const A&... args) {
    return detail::do_call<R>(function, detail::promote(args)...);
}

template <class R, class... A>
struct gfn<R(A...)> {
    gaddr raw;
    gfn() = default;
    constexpr gfn(std::nullptr_t) : raw(0) {}
    // `f = 0` (a null pointer constant in decomp code), as gp<T>
    template <class I> requires std::is_integral_v<I> constexpr gfn(I zero) : raw(static_cast<gaddr>(zero)) {}
    // native2: a host function as a guest function pointer (its registered guest code address, above); MWCC takes any
    // function's address for a callback slot whatever its declared signature
    template <class F> requires std::is_function_v<F> gfn(F* f) : raw(code_address(f)) {}
    static constexpr gfn from_raw(gaddr a) { gfn f(nullptr); f.raw = a; return f; }
    // gen1: a cast between two function-pointer types (`((GameCB)p0)(...)`, CGtLobbyPS2DirtySock::ForAllGamesFound: the
    // decomp's callback typedef and parameter disagree) is the same guest code address, as in C; explicit only
    template <class S> requires(!std::is_same_v<gfn<S>, gfn>) explicit constexpr gfn(gfn<S> o) : raw(o.raw) {}
    explicit constexpr operator bool() const { return raw != 0; }
    // through call_guest: an enabled native override at the target runs directly, else the original (dispatch)
    R operator()(A... args) const { return DirectCall<R, A...>::call(raw, args...); }   // perfA: direct when it can
    friend constexpr bool operator==(gfn a, gfn b) { return a.raw == b.raw; }
    friend constexpr bool operator==(gfn a, std::nullptr_t) { return a.raw == 0; }
    template <class I> requires std::is_integral_v<I>
    friend constexpr bool operator==(gfn a, I b) { return a.raw == static_cast<gaddr>(b); }
};
static_assert(sizeof(gfn<void()>) == 4 && std::is_trivially_copyable_v<gfn<void()>>);

// ---- virtual calls on objects built by original code ----
// [C] decomp docs/known.md N119: MWCC puts the vptr where the class's first virtual is declared, and the first slot
// is at vtable + 8 (component vtables are {0, 0, Update, Release}, N102). `slot_offset` is the byte offset into the
// vtable, the number in the decomp's vfunc_XX placeholder names; vslot(n) gives the n-th declared virtual.
// `this` is passed unchanged (the object's start, whatever vptr_offset is) [C SetActive__10CB3RaceCarFb @ 0x150EFC].
// No this-adjustment is ever needed for this binary: retail has no secondary vtables or adjusting thunks
// [C docs/abi-mwcc-ee.md §6, scan of the whole .vtables range].
constexpr std::uint32_t vslot(unsigned index) { return 8u + 4u * index; }
inline gaddr vtable_entry(gaddr object, std::uint32_t vptr_offset, std::uint32_t slot_offset) {
    const gaddr vtable = load<std::uint32_t>(object + vptr_offset);
    return load<std::uint32_t>(vtable + slot_offset);
}
template <class R = void, class... A>
inline R vcall(gaddr object, std::uint32_t vptr_offset, std::uint32_t slot_offset, const A&... args) {
    return call_guest<R>(vtable_entry(object, vptr_offset, slot_offset), gp<void>::from_raw(object), args...);
}
// The same for a generated stub of a de-virtualised decomp method (decomp2host T13): `self` is the method's `this`
// (a host pointer into guest memory, bounced if it is a host local), args are already stub_arg-mapped.
template <class R = void, class T, class... A>
inline R vcall_this(T* self, std::uint32_t vptr_offset, std::uint32_t slot_offset, const A&... args) {
    const PtrArg<T> s(self);
    return call_guest<R>(vtable_entry(s.raw, vptr_offset, slot_offset), s, args...);
}

// perfA: a de-virtualised method's call with its declared parameter types (decomp2host T13): the slot's target, then
// a direct call when it can (a host object's vptr read in place: no bounce copy needed to find the target)
template <class R, class T, class... A>
inline R vcall_direct(T* self, std::uint32_t vptr_offset, std::uint32_t slot_offset, A... args) {
    std::uint32_t vt;
    std::memcpy(&vt, reinterpret_cast<const std::uint8_t*>(self) + vptr_offset, 4);
    return DirectCall<R, T*, A...>::call(load<std::uint32_t>(vt + slot_offset), self, args...);
}

// ---- original -> native (override thunks) ----
// native_entry<&Fn> has the backend-neutral override signature; a backend adapts it to its own handler type
// (an interpreter backend: read a0..t3/f12..f19 and sp into CallArgs, run, write v0/f0, set pc = ra).
// Fn's parameters are read with the same layout call_guest writes (stack arguments from CallArgs::sp). A struct
// result is stored through the hidden pointer in a0 (a recorded store) and v0 is left alone, as MWCC's callees do
// [C docs/abi-mwcc-ee.md §4]. Variadic overrides are not supported.
using NativeEntry = void (*)(const CallArgs&, CallResult&);
template <auto Fn>
inline void native_entry(const CallArgs& args, CallResult& result) {
    const detail::IncomingScope incoming(args);
    using T = detail::fn_traits<decltype(Fn)>;
    using Rt = typename T::result;
    [&]<class... P>(std::tuple<P...>*) {
        using Pl = detail::Plan<detail::returns_indirect<Rt>, detail::ret_size<Rt>(), P...>;
        constexpr const auto& L = Pl::layout;
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            std::tuple<P...> params{detail::get<P>(args, L.slots[I])...};   // braced init: read left to right
            if constexpr (std::is_void_v<Rt>) std::apply(Fn, params);
            else if constexpr (detail::returns_indirect<Rt>)
                store<detail::bare<Rt>>(args.gpr[0].w[0], std::apply(Fn, params));
            else detail::store_result<Rt>(result, std::apply(Fn, params));
        }(std::index_sequence_for<P...>{});
    }(static_cast<typename T::args*>(nullptr));
}

// One override: replaces the original function at `address` (whose code is `code_bytes` long with FNV-1a 64
// `code_fnv1a64`, so a different game revision is never patched) by `entry`. `cost` = guest instructions reported per
// call [L: the retail function's static instruction count is a safe ceiling].
struct Override {
    gaddr address;
    std::uint32_t code_bytes;
    std::uint64_t code_fnv1a64;
    const char* name;            // the decomp's symbol name (mangled), for logs and disable lists
    std::uint32_t cost;
    NativeEntry entry;
};

}  // namespace b3host

#endif
