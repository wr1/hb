// treeparsepp — tree-shaped C++20 CLI framework where the CLI is its own documentation.
// C++ port of https://github.com/wr1/treeparse. Header-only.
// Self-contained: parsing and callback-struct reflection use only the standard library.
// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cctype>
#include <charconv>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <set>
#include <source_location>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

namespace tp {

inline constexpr const char* version_string = "0.1.0";

// ---------------------------------------------------------------- types / values
enum class type { str, int_, float_, bool_ };
inline constexpr type str = type::str;
inline constexpr type int_ = type::int_;
inline constexpr type float_ = type::float_;
inline constexpr type bool_ = type::bool_;

inline const char* type_name(type t) {
  switch (t) {
    case type::int_: return "int";
    case type::float_: return "float";
    case type::bool_: return "bool";
    default: return "str";
  }
}

/// A literal default/choice value. Remembers its kind so JSON stays typed.
struct value {
  enum class kind { str, int_, float_, bool_ } k = kind::str;
  std::string text;
  value() = default;
  value(const char* s) : k(kind::str), text(s) {}
  value(std::string s) : k(kind::str), text(std::move(s)) {}
  value(std::string_view s) : k(kind::str), text(s) {}
  value(bool b) : k(kind::bool_), text(b ? "true" : "false") {}
  template <class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool>, int> = 0>
  value(I i) : k(kind::int_), text(std::to_string(i)) {}
  template <class F, std::enable_if_t<std::is_floating_point_v<F>, int> = 0>
  value(F f) : k(kind::float_) {
    std::ostringstream os;
    os << f;
    text = os.str();
    if (text.find_first_of(".eEn") == std::string::npos) text += ".0";
  }
  /// Display form, Python-style for bools (True/False) like treeparse help.
  std::string display() const {
    if (k == kind::bool_) return text == "true" ? "True" : "False";
    return text;
  }
};

/// nargs: none (single), "?", "*", "+", or an exact count.
struct nargs_t {
  std::variant<std::monostate, std::string, int> v;
  nargs_t() = default;
  nargs_t(const char* s) : v(std::string(s)) {}
  nargs_t(std::string s) : v(std::move(s)) {}
  nargs_t(int n) : v(n) {}
  bool none() const { return std::holds_alternative<std::monostate>(v); }
  bool is(const char* s) const {
    auto p = std::get_if<std::string>(&v);
    return p && *p == s;
  }
  bool optional() const { return is("?") || is("*"); }
  bool list() const {
    if (is("*") || is("+")) return true;
    auto n = std::get_if<int>(&v);
    return n && *n != 1;
  }
};

// ---------------------------------------------------------------- models
struct argument {
  std::string name;
  std::string dest{};  // empty -> name
  type arg_type = type::str;
  std::string help{};
  nargs_t nargs{};
  std::optional<value> default_{};
  std::optional<std::vector<value>> choices{};
  int sort_key = 0;
  bool show_type = true;
  std::string get_dest() const { return dest.empty() ? name : dest; }
};

struct option {
  std::vector<std::string> flags;
  std::string dest{};  // empty -> first long flag, dashes -> underscores
  type arg_type = type::str;
  std::string help{};
  std::optional<value> default_{};
  nargs_t nargs{};
  std::optional<std::vector<value>> choices{};
  int sort_key = 0;
  bool required = false;
  bool inherit = true;
  bool flag = false;  // boolean switch, no value
  std::string get_dest() const {
    if (!dest.empty()) return dest;
    std::string f;
    for (auto& x : flags)
      if (x.rfind("--", 0) == 0) { f = x; break; }
    if (f.empty() && !flags.empty()) f = flags.front();
    if (f.empty()) throw std::invalid_argument("No flags defined for option");
    while (!f.empty() && f.front() == '-') f.erase(0, 1);
    std::replace(f.begin(), f.end(), '-', '_');
    return f;
  }
  std::vector<std::string> sorted_flags() const {
    auto v = flags;
    std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) {
      return a.size() != b.size() ? a.size() > b.size() : a < b;
    });
    return v;
  }
  type effective_type() const { return flag ? type::bool_ : arg_type; }
};

/// Parsed values for one invocation, keyed by dest. Missing key = not given and no default.
using values = std::map<std::string, std::vector<std::string>>;

/// One declared CLI parameter as seen by validation.
struct declared {
  std::string dest;
  type arg_type;
  bool list;
};

/// Type-erased callback produced by tp::bind (reflection happens there).
struct callback {
  std::string name;  // reflected Params type name, or "" for nullary
  std::vector<std::string> fields;  // "name: type" for messages
  std::function<void(const values&)> invoke;
  std::function<std::vector<std::string>(const std::vector<declared>&)> check;  // returns problems
  explicit operator bool() const { return static_cast<bool>(invoke); }
};

struct command {
  std::string name;
  std::string help{};
  tp::callback callback{};
  std::vector<argument> arguments{};
  std::vector<option> options{};
  int sort_key = 0;
  std::string doc{};  // long description (python docstring analogue), shown by --hv
  std::vector<command> chained{};  // non-empty -> this is a chain
  bool is_chain() const { return !chained.empty(); }
};

/// Convenience constructor for chains: runs commands in sequence with shared args/options.
inline command chain(std::string name, std::vector<command> cmds, std::string help = "", int sort_key = 0) {
  if (help.empty())
    for (size_t i = 0; i < cmds.size(); ++i) help += (i ? " \xe2\x9e\x9c " : "") + cmds[i].name;
  command c{.name = std::move(name), .help = std::move(help), .sort_key = sort_key};
  c.chained = std::move(cmds);
  return c;
}

// ---------------------------------------------------------------- colour (same roles and palettes as treeparse)
/// Built-in help palette. Construct from a name (`"github"`) or an id.
struct color_theme {
  enum class id { default_, monochrome, mononeon, red_white_blue, github, monokai, tokyo_night };
  id which = id::default_;
  color_theme() = default;
  constexpr color_theme(id i) noexcept : which(i) {}
  color_theme(const char* name) : which(from_name(name ? name : "")) {}
  color_theme(const std::string& name) : which(from_name(name)) {}
  color_theme(std::string_view name) : which(from_name(name)) {}
  static id from_name(std::string_view name);
};

/// Rich-style style strings, one per help role. `from_theme` matches treeparse's
/// `color_config.from_theme`. An explicit `group::colors` overrides the theme.
struct color_config {
  std::string app = "bold bright_cyan";
  std::string group = "bold green";
  std::string command = "cyan";
  std::string argument = "orange1";
  std::string option = "orange";
  std::string option_help = "italic orange";
  std::string requested_help = "bold white";
  std::string normal_help = "bold rgb(180,180,180)";
  std::string type_color = "dim white";
  std::string connector = "rgb(45,45,45)";
  std::string guide = "rgb(45,45,45)";
  static color_config from_theme(color_theme theme);
};

inline color_theme::id color_theme::from_name(std::string_view name) {
  if (name == "default") return id::default_;
  if (name == "monochrome") return id::monochrome;
  if (name == "mononeon") return id::mononeon;
  if (name == "red_white_blue") return id::red_white_blue;
  if (name == "github") return id::github;
  if (name == "monokai") return id::monokai;
  if (name == "tokyo_night") return id::tokyo_night;
  throw std::invalid_argument(
      "unknown color theme '" + std::string(name) +
      "' (expected default, monochrome, mononeon, red_white_blue, github, monokai, tokyo_night)");
}

inline color_config color_config::from_theme(color_theme theme) {
  color_config c;
  switch (theme.which) {
    case color_theme::id::default_: break;
    case color_theme::id::monochrome:
      c.app = "bold italic rgb(200,200,200)";
      c.group = "bold rgb(180,180,180)";
      c.command = "rgb(160,160,160)";
      c.argument = "rgb(140,140,140)";
      c.option = "rgb(120,120,120)";
      c.option_help = "italic rgb(100,100,100)";
      c.requested_help = "rgb(255,255,255)";
      c.normal_help = "bold rgb(200,200,200)";
      c.type_color = "rgb(160,160,160)";
      c.connector = "rgb(80,80,80)";
      c.guide = "rgb(80,80,80)";
      break;
    case color_theme::id::mononeon:
      c.app = "bold italic rgb(57,255,20)";
      c.group = "bold rgb(51,229,18)";
      c.command = "rgb(46,204,16)";
      c.argument = "rgb(40,179,14)";
      c.option = "rgb(34,153,12)";
      c.option_help = "italic rgb(29,128,10)";
      c.requested_help = "rgb(57,255,20)";
      c.normal_help = "rgb(46,204,16)";
      c.type_color = "rgb(40,179,14)";
      c.connector = "rgb(29,128,10)";
      c.guide = "rgb(29,128,10)";
      break;
    case color_theme::id::red_white_blue:
      c.app = "bold rgb(255,50,50)";
      c.group = "bold rgb(160,180,255)";
      c.command = "rgb(80,90,255)";
      c.argument = "rgb(237,237,237)";
      c.option = "rgb(255,50,50)";
      c.option_help = "italic rgb(255,80,80)";
      c.requested_help = "bold rgb(237,237,237)";
      c.normal_help = "bold rgb(185,185,185)";
      c.type_color = "dim rgb(120,140,255)";
      c.connector = "rgb(105,105,105)";
      c.guide = "rgb(95,95,95)";
      break;
    case color_theme::id::github:
      c.app = "bold rgb(210,168,255)";
      c.group = "bold rgb(121,192,255)";
      c.command = "rgb(165,214,255)";
      c.argument = "rgb(255,166,87)";
      c.option = "rgb(255,123,114)";
      c.option_help = "italic rgb(255,123,114)";
      c.requested_help = "bold rgb(230,237,243)";
      c.normal_help = "rgb(139,148,158)";
      c.type_color = "dim rgb(121,192,255)";
      c.connector = "rgb(48,54,61)";
      c.guide = "rgb(48,54,61)";
      break;
    case color_theme::id::tokyo_night:
      c.app = "bold rgb(187,154,247)";
      c.group = "bold rgb(125,207,255)";
      c.command = "rgb(122,162,247)";
      c.argument = "rgb(255,158,100)";
      c.option = "rgb(247,118,142)";
      c.option_help = "italic rgb(247,118,142)";
      c.requested_help = "bold rgb(192,202,245)";
      c.normal_help = "rgb(86,95,137)";
      c.type_color = "dim rgb(125,207,255)";
      c.connector = "rgb(31,35,53)";
      c.guide = "rgb(31,35,53)";
      break;
    case color_theme::id::monokai:
      c.app = "bold rgb(166,226,46)";
      c.group = "bold rgb(102,217,232)";
      c.command = "rgb(166,226,46)";
      c.argument = "rgb(174,129,255)";
      c.option = "rgb(249,38,114)";
      c.option_help = "italic rgb(249,38,114)";
      c.requested_help = "bold rgb(248,248,242)";
      c.normal_help = "rgb(117,113,94)";
      c.type_color = "rgb(102,217,232)";
      c.connector = "rgb(73,72,62)";
      c.guide = "rgb(73,72,62)";
      break;
  }
  return c;
}

/// group and cli are the same model: a cli is reusable as a subgroup in another cli.
struct group {
  std::string name;
  std::string help{};
  std::vector<group> subgroups{};
  std::vector<command> commands{};
  std::vector<option> options{};
  std::vector<argument> arguments{};
  int sort_key = 0;
  bool fold = false;
  std::string default_{};  // child command to route to when next token is not a child
  // cli-level settings (used on the root only)
  tp::callback callback{};  // flat cli: root acts as the command
  std::string version{};
  int max_width = 120;
  bool show_types = true;
  bool show_defaults = true;
  bool line_connect = false;
  /// Help palette. Names match treeparse: "default", "monochrome", "mononeon",
  /// "red_white_blue", "github", "monokai", "tokyo_night".
  color_theme theme{};
  /// When set, these role styles replace `theme` (treeparse `colors=`).
  std::optional<color_config> colors{};
  bool is_flat() const { return subgroups.empty() && commands.empty(); }
  bool is_flat_command() const { return is_flat() && static_cast<bool>(callback); }
  color_config palette() const { return colors ? *colors : color_config::from_theme(theme); }

  int run(int argc, const char* const* argv);
  int run(std::vector<std::string> args, std::ostream& out = std::cout, std::ostream& err = std::cerr);
  std::string json() const;
  /// `color` forces ANSI. `run` turns colour on for a terminal (see `detail::color_enabled`).
  std::string help_text(const std::vector<std::string>& path = {}, bool verbose = false, bool color = false) const;
  std::string stub_text() const;
  std::vector<std::string> validate() const;  // definition errors (empty == ok)
};
using cli = group;

// ---------------------------------------------------------------- reflection-based binding
namespace detail {

template <class T> struct is_optional : std::false_type {};
template <class T> struct is_optional<std::optional<T>> : std::true_type { using inner = T; };
template <class T> struct is_vector : std::false_type {};
template <class T, class A> struct is_vector<std::vector<T, A>> : std::true_type { using inner = T; };

// ---- aggregate reflection (self-contained; replaces boost-ext/reflect) --------------
// Field count comes from aggregate initialization, field types/access from structured
// bindings, and field names from the compiler's rendered function signature (GCC/Clang,
// via std::source_location). No external library.
struct reflect_probe {
  void* TP_MEMBER;
};
template <class T> struct reflect_ref {
  T& ref_;
};
template <class T> reflect_ref(T&) -> reflect_ref<T>;
template <class T> extern const T reflect_ext{};
template <auto... Vs> consteval std::string_view member_sig() { return std::source_location::current().function_name(); }
template <class T> consteval std::string_view type_sig() { return std::source_location::current().function_name(); }

struct member_name_info {
  static constexpr auto name = member_sig<reflect_ref{reflect_ext<reflect_probe>.TP_MEMBER}>();
  static constexpr auto begin = name[name.find("TP_MEMBER") - 1];
  static constexpr auto end = name.substr(name.find("TP_MEMBER") + std::size(std::string_view{"TP_MEMBER"}));
};

struct any_convert {
  template <class T> operator T() const;
};
template <class T, class... Ts> consteval std::size_t field_count() {
  if constexpr (requires { T{Ts{}...}; } && !requires { T{Ts{}..., any_convert{}}; })
    return sizeof...(Ts);
  else if constexpr (sizeof...(Ts) < 64)
    return field_count<T, Ts..., any_convert>();
  else
    return sizeof...(Ts);
}
template <class T> inline constexpr std::size_t nmembers = field_count<std::remove_cvref_t<T>>();

template <class T> constexpr auto tie_impl(T&, std::integral_constant<std::size_t, 0>) { return std::tuple<>{}; }
#define TP_TIE(N, ...)                                                          \
  template <class T> constexpr auto tie_impl(T& t, std::integral_constant<std::size_t, N>) { \
    auto& [__VA_ARGS__] = t;                                                    \
    return std::tie(__VA_ARGS__);                                              \
  }
TP_TIE(1, a)
TP_TIE(2, a, b)
TP_TIE(3, a, b, c)
TP_TIE(4, a, b, c, d)
TP_TIE(5, a, b, c, d, e)
TP_TIE(6, a, b, c, d, e, f)
TP_TIE(7, a, b, c, d, e, f, g)
TP_TIE(8, a, b, c, d, e, f, g, h)
TP_TIE(9, a, b, c, d, e, f, g, h, i)
TP_TIE(10, a, b, c, d, e, f, g, h, i, j)
TP_TIE(11, a, b, c, d, e, f, g, h, i, j, k)
TP_TIE(12, a, b, c, d, e, f, g, h, i, j, k, l)
TP_TIE(13, a, b, c, d, e, f, g, h, i, j, k, l, m)
TP_TIE(14, a, b, c, d, e, f, g, h, i, j, k, l, m, n)
TP_TIE(15, a, b, c, d, e, f, g, h, i, j, k, l, m, n, o)
TP_TIE(16, a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, p)
#undef TP_TIE

template <class T> constexpr auto tie(T& t) { return tie_impl(t, std::integral_constant<std::size_t, nmembers<T>>{}); }
template <std::size_t N, class T> constexpr decltype(auto) nth(T& t) { return std::get<N>(tie(t)); }

template <std::size_t I, class T>
using member_type = std::remove_cvref_t<
    std::tuple_element_t<I, decltype(tie(std::declval<std::remove_cvref_t<T>&>()))>>;

template <std::size_t I, class T> constexpr decltype(auto) get(T&& t) { return nth<I>(t); }

template <std::size_t N, class T> consteval std::string_view member_name() {
  constexpr std::string_view fn = member_sig<reflect_ref{nth<N>(reflect_ext<std::remove_cvref_t<T>>)}>();
  constexpr auto pos = fn.find(member_name_info::end);
  static_assert(pos != std::string_view::npos, "treeparsepp: could not reflect member name");
  constexpr std::string_view tmp = fn.substr(0, pos);
  return tmp.substr(tmp.find_last_of(member_name_info::begin) + 1);
}

template <class T> consteval std::string_view type_name() {
  constexpr std::string_view s = type_sig<T>();
  constexpr auto b = s.find("T = ") + 4;
  constexpr auto e = s.find_first_of(";]", b);
  constexpr std::string_view q = s.substr(b, e - b);       // qualified, e.g. "ns::Foo" or "std::vector<int>"
  constexpr std::string_view base = q.substr(0, q.find('<'));  // drop template args
  return base.substr(base.find_last_of("::") + 1);             // drop namespace(s)
}

template <class T, class F> constexpr void for_each(F&& f) {
  [&]<std::size_t... I>(std::index_sequence<I...>) {
    (f(std::integral_constant<std::size_t, I>{}), ...);
  }(std::make_index_sequence<nmembers<T>>{});
}

template <class T> constexpr bool is_scalar_v =
    std::is_same_v<T, std::string> || std::is_same_v<T, bool> || std::is_integral_v<T> || std::is_floating_point_v<T>;

template <class T> constexpr bool supported_v = [] {
  if constexpr (is_optional<T>::value) {
    using I = typename is_optional<T>::inner;
    if constexpr (is_vector<I>::value) return is_scalar_v<typename is_vector<I>::inner>;
    else return is_scalar_v<I>;
  } else if constexpr (is_vector<T>::value) {
    return is_scalar_v<typename is_vector<T>::inner>;
  } else {
    return is_scalar_v<T>;
  }
}();

template <class S> constexpr type scalar_kind() {
  if constexpr (std::is_same_v<S, bool>) return type::bool_;
  else if constexpr (std::is_integral_v<S>) return type::int_;
  else if constexpr (std::is_floating_point_v<S>) return type::float_;
  else return type::str;
}
template <class S> std::string scalar_name() {
  if constexpr (std::is_same_v<S, std::string>) return "std::string";
  else return std::string(detail::type_name<S>());
}

struct field_shape {
  type kind;
  bool list;
  bool opt;
  std::string pretty;
};
template <class T> field_shape shape() {
  if constexpr (is_optional<T>::value) {
    auto s = shape<typename is_optional<T>::inner>();
    return {s.kind, s.list, true, "std::optional<" + s.pretty + ">"};
  } else if constexpr (is_vector<T>::value) {
    using I = typename is_vector<T>::inner;
    return {scalar_kind<I>(), true, false, "std::vector<" + scalar_name<I>() + ">"};
  } else {
    return {scalar_kind<T>(), false, false, scalar_name<T>()};
  }
}

inline bool to_bool(std::string s) {
  for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (s == "yes" || s == "true" || s == "t" || s == "y" || s == "1" || s == "on") return true;
  if (s == "no" || s == "false" || s == "f" || s == "n" || s == "0" || s == "off") return false;
  throw std::invalid_argument("Boolean value expected, got '" + s + "'");
}

template <class S> S convert(const std::string& s) {
  if constexpr (std::is_same_v<S, std::string>) return s;
  else if constexpr (std::is_same_v<S, bool>) return to_bool(s);
  else if constexpr (std::is_integral_v<S>) {
    S v{};
    auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || p != s.data() + s.size()) throw std::invalid_argument("invalid int value: '" + s + "'");
    return v;
  } else {
    size_t idx = 0;
    double d = std::stod(s, &idx);
    if (idx != s.size()) throw std::invalid_argument("invalid float value: '" + s + "'");
    return static_cast<S>(d);
  }
}

template <class T> void assign(T& out, const std::vector<std::string>& raw) {
  if constexpr (is_optional<T>::value) {
    typename is_optional<T>::inner v{};
    assign(v, raw);
    out = std::move(v);
  } else if constexpr (is_vector<T>::value) {
    out.clear();
    for (auto& r : raw) out.push_back(convert<typename is_vector<T>::inner>(r));
  } else {
    if (!raw.empty()) out = convert<T>(raw.back());
  }
}

}  // namespace detail

/// Bind a callback taking one aggregate parameter struct. Field names and types are
/// reflected (standard library only) and validated against the declared arguments/options
/// when the cli starts, mirroring treeparse's signature validation.
template <class Params, class F>
callback bind(F&& fn) {
  using P = std::remove_cvref_t<Params>;
  static_assert(std::is_aggregate_v<P>, "treeparsepp: callback parameter must be an aggregate struct");
  constexpr auto N = detail::nmembers<P>;
  [&]<std::size_t... I>(std::index_sequence<I...>) {
    static_assert((detail::supported_v<detail::member_type<I, P>> && ...),
                  "treeparsepp: field types must be std::string, bool, integral, floating, "
                  "or std::optional/std::vector of those");
  }(std::make_index_sequence<N>{});

  callback cb;
  cb.name = std::string(detail::type_name<P>());
  std::vector<std::pair<std::string, detail::field_shape>> fields;
  detail::for_each<P>([&](auto I) {
    fields.emplace_back(std::string(detail::member_name<I, P>()), detail::shape<detail::member_type<I, P>>());
  });
  for (auto& [n, s] : fields) cb.fields.push_back(n + ": " + s.pretty);

  cb.invoke = [f = std::forward<F>(fn)](const values& vals) {
    P p{};
    detail::for_each<P>([&](auto I) {
      auto it = vals.find(std::string(detail::member_name<I, P>()));
      if (it != vals.end()) detail::assign(detail::get<I>(p), it->second);
    });
    f(p);
  };
  cb.check = [fields, name = cb.name](const std::vector<declared>& decl) {
    std::vector<std::string> problems;
    std::set<std::string> fnames, dnames;
    for (auto& [n, s] : fields) fnames.insert(n);
    for (auto& d : decl) dnames.insert(d.dest);
    std::vector<std::string> missing, extra;
    for (auto& n : fnames) if (!dnames.count(n)) missing.push_back(n);
    for (auto& n : dnames) if (!fnames.count(n)) extra.push_back(n);
    if (!missing.empty() || !extra.empty()) {
      for (auto& m : missing) {
        std::string t;
        for (auto& [n, s] : fields) if (n == m) t = s.pretty;
        problems.push_back("In callback but missing from CLI definition: '" + m + "' (" + t +
                           ")  ->  add argument{.name=\"" + m + "\"} or option{.flags={\"--" + m + "\"}}");
      }
      for (auto& e : extra)
        problems.push_back("In CLI but not in callback: '" + e + "'  ->  remove or rename to match a field of " + name);
      return problems;
    }
    for (auto& d : decl) {
      for (auto& [n, s] : fields) {
        if (n != d.dest) continue;
        bool ok = s.kind == d.arg_type && s.list == d.list;
        if (!ok)
          problems.push_back("'" + n + "': callback expects " + s.pretty + ", CLI defines " +
                             (d.list ? std::string("list[") + type_name(d.arg_type) + "]" : type_name(d.arg_type)));
      }
    }
    return problems;
  };
  return cb;
}

namespace detail {
template <class M> struct unary_arg;
template <class R, class C, class A> struct unary_arg<R (C::*)(A) const> { using type = A; };
template <class R, class C, class A> struct unary_arg<R (C::*)(A)> { using type = A; };
}  // namespace detail

/// Deduce Params from a unary callable `void(const Params&)`.
template <class F>
  requires(!std::is_invocable_v<F>)
callback bind(F&& fn) {
  using Arg = typename detail::unary_arg<decltype(&std::remove_cvref_t<F>::operator())>::type;
  return bind<std::remove_cvref_t<Arg>>(std::forward<F>(fn));
}
template <class R, class A>
callback bind(R (*fn)(A)) {
  return bind<std::remove_cvref_t<A>>([fn](const std::remove_cvref_t<A>& p) { fn(p); });
}

/// Nullary callback: no arguments/options allowed.
template <class F>
  requires std::is_invocable_v<F>
callback bind(F&& fn) {
  callback cb;
  cb.invoke = [f = std::forward<F>(fn)](const values&) { f(); };
  cb.check = [](const std::vector<declared>& decl) {
    std::vector<std::string> p;
    for (auto& d : decl) p.push_back("In CLI but not in callback: '" + d.dest + "'  ->  callback takes no parameters");
    return p;
  };
  return cb;
}

// ---------------------------------------------------------------- implementation
namespace detail {

inline std::string join(const std::vector<std::string>& v, const std::string& sep) {
  std::string r;
  for (size_t i = 0; i < v.size(); ++i) r += (i ? sep : "") + v[i];
  return r;
}

struct node_ref {
  const group* g = nullptr;
  const command* c = nullptr;
  const std::string& name() const { return g ? g->name : c->name; }
  int sort_key() const { return g ? g->sort_key : c->sort_key; }
  const std::string& help() const { return g ? g->help : c->help; }
};

inline std::vector<node_ref> children(const group& g) {
  std::vector<node_ref> v;
  for (auto& s : g.subgroups) v.push_back({&s, nullptr});
  for (auto& c : g.commands) v.push_back({nullptr, &c});
  std::stable_sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.sort_key() < b.sort_key(); });
  return v;
}

template <class T> std::vector<const T*> sorted(const std::vector<T>& v) {
  std::vector<const T*> r;
  for (auto& x : v) r.push_back(&x);
  std::stable_sort(r.begin(), r.end(), [](auto a, auto b) { return a->sort_key < b->sort_key; });
  return r;
}

/// Effective arguments/options of a command or chain (chains merge their parts).
inline std::vector<argument> eff_args(const command& c) {
  if (!c.is_chain()) return c.arguments;
  std::vector<argument> r;
  for (auto& s : c.chained) for (auto& a : eff_args(s)) r.push_back(a);
  return r;
}
inline std::vector<option> eff_opts(const command& c) {
  if (!c.is_chain()) return c.options;
  std::vector<option> r;
  for (auto& s : c.chained) for (auto& o : eff_opts(s)) r.push_back(o);
  return r;
}
inline std::vector<argument> node_args(node_ref n) { return n.g ? n.g->arguments : eff_args(*n.c); }
inline std::vector<option> node_opts(node_ref n) { return n.g ? n.g->options : eff_opts(*n.c); }

inline std::string choices_str(const std::vector<value>& ch) {
  std::vector<std::string> s;
  for (auto& c : ch) s.push_back(c.display());
  return join(s, "|");
}

inline std::string default_display(const value& v) {
  std::string t = v.display();
  if (const char* home = std::getenv("HOME")) {
    std::string h = home;
    if (!h.empty() && h != "/" && (t == h || t.rfind(h + "/", 0) == 0)) t = "~" + t.substr(h.size());
  }
  return t;
}

// ---- JSON
inline std::string jstr(const std::string& s) {
  std::string r = "\"";
  for (unsigned char c : s) {
    switch (c) {
      case '"': r += "\\\""; break;
      case '\\': r += "\\\\"; break;
      case '\n': r += "\\n"; break;
      case '\t': r += "\\t"; break;
      case '\r': r += "\\r"; break;
      default:
        if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); r += b; }
        else r += static_cast<char>(c);
    }
  }
  return r + "\"";
}
inline std::string jval(const value& v) {
  return v.k == value::kind::str ? jstr(v.text) : (v.k == value::kind::bool_ ? v.text : v.text);
}
inline std::string jnargs(const nargs_t& n) {
  if (auto s = std::get_if<std::string>(&n.v)) return jstr(*s);
  if (auto i = std::get_if<int>(&n.v)) return std::to_string(*i);
  return "null";
}
inline std::string jchoices(const std::optional<std::vector<value>>& c) {
  if (!c) return "null";
  std::vector<std::string> s;
  for (auto& x : *c) s.push_back(jval(x));
  return "[" + join(s, ", ") + "]";
}

// Single-line JSON (Python's `json.dumps(obj)` spacing: ", " / ": "). Indentation
// and newlines are ~half the bytes and buy a machine nothing; -h is the human view.
inline std::string json_list(const std::vector<std::string>& objs) {
  return "[" + join(objs, ", ") + "]";
}
inline std::string json_obj(const std::vector<std::pair<std::string, std::string>>& kv) {
  std::vector<std::string> parts;
  for (auto& [k, v] : kv) parts.push_back(jstr(k) + ": " + v);
  return "{" + join(parts, ", ") + "}";
}
inline std::string json_option(const option& o) {
  std::vector<std::string> fl;
  for (auto& f : o.flags) fl.push_back(jstr(f));
  return json_obj({{"flags", "[" + join(fl, ", ") + "]"},
                   {"dest", o.dest.empty() ? "null" : jstr(o.dest)},
                   {"help", jstr(o.help)},
                   {"default", o.default_ ? jval(*o.default_) : "null"},
                   {"nargs", jnargs(o.nargs)},
                   {"choices", jchoices(o.choices)},
                   {"sort_key", std::to_string(o.sort_key)},
                   {"required", o.required ? "true" : "false"},
                   {"inherit", o.inherit ? "true" : "false"},
                   {"flag", o.flag ? "true" : "false"},
                   {"arg_type", jstr(type_name(o.effective_type()))}});
}
inline std::string json_argument(const argument& a) {
  return json_obj({{"name", jstr(a.name)},
                   {"dest", a.dest.empty() ? "null" : jstr(a.dest)},
                   {"help", jstr(a.help)},
                   {"nargs", jnargs(a.nargs)},
                   {"default", a.default_ ? jval(*a.default_) : "null"},
                   {"choices", jchoices(a.choices)},
                   {"sort_key", std::to_string(a.sort_key)},
                   {"show_type", a.show_type ? "true" : "false"},
                   {"arg_type", jstr(type_name(a.arg_type))}});
}

inline std::string json_command(const command& c);
inline std::string json_common_head(const std::string& name, const std::string& help, int sk,
                                    const std::vector<option>& opts, const std::vector<argument>& args,
                                    std::vector<std::pair<std::string, std::string>>& kv) {
  kv.push_back({"name", jstr(name)});
  kv.push_back({"help", jstr(help)});
  kv.push_back({"sort_key", std::to_string(sk)});
  std::vector<std::string> o, a;
  for (auto* x : sorted(opts)) o.push_back(json_option(*x));
  for (auto* x : sorted(args)) a.push_back(json_argument(*x));
  kv.push_back({"options", json_list(o)});
  kv.push_back({"arguments", json_list(a)});
  return {};
}
inline std::string json_command(const command& c) {
  std::vector<std::pair<std::string, std::string>> kv;
  json_common_head(c.name, c.help, c.sort_key, c.is_chain() ? std::vector<option>{} : c.options,
                   c.is_chain() ? std::vector<argument>{} : c.arguments, kv);
  if (c.is_chain()) {
    kv.push_back({"type", "\"chain\""});
    std::vector<std::string> ch, docs;
    for (auto& s : c.chained) {
      ch.push_back(json_command(s));
      if (!s.doc.empty())
        docs.push_back(json_obj({{"command", jstr(s.name)}, {"docstring", jstr(s.doc)}}));
    }
    kv.push_back({"chained", json_list(ch)});
    kv.push_back({"docstring", json_list(docs)});
  } else {
    kv.push_back({"type", "\"command\""});
    kv.push_back({"callback", jstr(c.callback.name)});
    kv.push_back({"docstring", jstr(c.doc)});
  }
  return json_obj(kv);
}
inline std::string json_group(const group& g, bool root) {
  std::vector<std::pair<std::string, std::string>> kv;
  json_common_head(g.name, g.help, g.sort_key, g.options, g.arguments, kv);
  if (g.is_flat_command()) {
    kv.push_back({"type", "\"command\""});
    kv.push_back({"callback", jstr(g.callback.name)});
    kv.push_back({"docstring", "\"\""});
  } else {
    kv.push_back({"type", root ? "\"cli\"" : "\"group\""});
  }
  // NB: `fold` and group `default` are human-help only (cf. treeparse's structure_dict).
  std::vector<std::string> sg, cm;
  for (auto* s : sorted(g.subgroups)) sg.push_back(json_group(*s, false));
  for (auto* c : sorted(g.commands)) cm.push_back(json_command(*c));
  kv.push_back({"subgroups", json_list(sg)});
  kv.push_back({"commands", json_list(cm)});
  return json_obj(kv);
}

/// JSON for one node (used by `path -j` to scope discovery to a subtree).
inline std::string json_node(node_ref n) { return n.g ? json_group(*n.g, false) : json_command(*n.c); }

// ---- help tree
inline size_t ulen(const std::string& s) {  // utf-8 code points
  size_t n = 0;
  for (unsigned char c : s) n += (c & 0xC0) != 0x80;
  return n;
}
inline std::vector<std::string> wrap(const std::string& text, int width) {
  if (width <= 0) width = 20;
  std::vector<std::string> lines;
  std::istringstream is(text);
  std::string w, cur;
  while (is >> w) {
    if (!cur.empty() && static_cast<int>(cur.size() + 1 + w.size()) > width) { lines.push_back(cur); cur = w; }
    else cur += (cur.empty() ? "" : " ") + w;
  }
  if (!cur.empty()) lines.push_back(cur);
  return lines;
}

/// One styled slice of a help line. `style` is a Rich-like string ("bold rgb(1,2,3)").
struct span {
  std::string text;
  std::string style;
};
using spans = std::vector<span>;

struct style_spec {
  bool bold = false, dim = false, italic = false, underline = false;
  enum class ck { none, ansi, idx, rgb } kind = ck::none;
  int a = 0, r = 0, g = 0, b = 0;
};

inline bool take_rgb(std::string_view tok, int& r, int& g, int& b) {
  if (tok.size() < 6 || tok.substr(0, 4) != "rgb(" || tok.back() != ')') return false;
  auto body = tok.substr(4, tok.size() - 5);
  int vals[3]{};
  int n = 0;
  for (size_t i = 0; n < 3 && i <= body.size();) {
    while (i < body.size() && (body[i] == ' ' || body[i] == ',')) ++i;
    if (i >= body.size()) break;
    int v = 0;
    bool any = false;
    while (i < body.size() && body[i] >= '0' && body[i] <= '9') {
      any = true;
      v = v * 10 + (body[i] - '0');
      if (v > 255) return false;
      ++i;
    }
    if (!any) return false;
    vals[n++] = v;
  }
  if (n != 3) return false;
  r = vals[0];
  g = vals[1];
  b = vals[2];
  return true;
}

inline bool named_color(std::string_view s, style_spec& st) {
  auto ansi = [&](int n) { st.kind = style_spec::ck::ansi; st.a = n; };
  if (s == "black") return ansi(0), true;
  if (s == "red") return ansi(1), true;
  if (s == "green") return ansi(2), true;
  if (s == "yellow") return ansi(3), true;
  if (s == "blue") return ansi(4), true;
  if (s == "magenta") return ansi(5), true;
  if (s == "cyan") return ansi(6), true;
  if (s == "white") return ansi(7), true;
  if (s == "bright_black") return ansi(8), true;
  if (s == "bright_red") return ansi(9), true;
  if (s == "bright_green") return ansi(10), true;
  if (s == "bright_yellow") return ansi(11), true;
  if (s == "bright_blue") return ansi(12), true;
  if (s == "bright_magenta") return ansi(13), true;
  if (s == "bright_cyan") return ansi(14), true;
  if (s == "bright_white") return ansi(15), true;
  // treeparse's default theme asks for "orange", which Rich does not define.
  // Draw it as orange1 (xterm 214, the orange Rich does ship).
  if (s == "orange" || s == "orange1") {
    st.kind = style_spec::ck::idx;
    st.a = 214;
    return true;
  }
  return false;
}

inline style_spec parse_style(std::string_view in) {
  style_spec st;
  for (size_t i = 0; i < in.size();) {
    while (i < in.size() && in[i] == ' ') ++i;
    if (i >= in.size()) break;
    size_t j = i;
    if (in.substr(i).starts_with("rgb(")) {
      auto p = in.find(')', i);
      j = p == std::string_view::npos ? in.size() : p + 1;
    } else {
      while (j < in.size() && in[j] != ' ') ++j;
    }
    auto tok = in.substr(i, j - i);
    i = j;
    if (tok == "bold") st.bold = true;
    else if (tok == "dim") st.dim = true;
    else if (tok == "italic") st.italic = true;
    else if (tok == "underline") st.underline = true;
    else if (int r, g, b; take_rgb(tok, r, g, b)) {
      st.kind = style_spec::ck::rgb;
      st.r = r;
      st.g = g;
      st.b = b;
    } else {
      named_color(tok, st);
    }
  }
  return st;
}

inline std::string sgr(const style_spec& st) {
  std::string o;
  auto add = [&](std::string p) {
    if (!o.empty()) o += ';';
    o += std::move(p);
  };
  if (st.bold) add("1");
  if (st.dim) add("2");
  if (st.italic) add("3");
  if (st.underline) add("4");
  if (st.kind == style_spec::ck::ansi) add(std::to_string(st.a < 8 ? 30 + st.a : 90 + (st.a - 8)));
  else if (st.kind == style_spec::ck::idx) add("38;5;" + std::to_string(st.a));
  else if (st.kind == style_spec::ck::rgb)
    add("38;2;" + std::to_string(st.r) + ";" + std::to_string(st.g) + ";" + std::to_string(st.b));
  return o;
}

inline std::string apply_style(std::string_view text, std::string_view style, bool color) {
  if (!color || style.empty() || text.empty()) return std::string(text);
  auto code = sgr(parse_style(style));
  if (code.empty()) return std::string(text);
  return "\033[" + code + "m" + std::string(text) + "\033[0m";
}

/// Colour for a real terminal on cout/cerr. A capturing ostream stays plain, so tests
/// and pipes keep the byte-identical tree. NO_COLOR wins; FORCE_COLOR paints stdout/stderr
/// even when they are not a tty (same rule as Rich).
inline bool color_enabled(std::ostream& os) {
  if (std::getenv("NO_COLOR")) return false;
  const bool std_stream = (&os == &std::cout) || (&os == &std::cerr);
  if (!std_stream) return false;
  if (const char* term = std::getenv("TERM"); term && std::string_view(term) == "dumb" && !std::getenv("FORCE_COLOR"))
    return false;
  if (std::getenv("FORCE_COLOR")) return true;
  int fd = (&os == &std::cout) ? STDOUT_FILENO : STDERR_FILENO;
  return ::isatty(fd) == 1;
}

struct renderer {
  const group& root;
  bool verbose = false;
  bool color = false;
  color_config colors;

  renderer(const group& g, bool v, bool c) : root(g), verbose(v), color(c), colors(g.palette()) {}

  std::string arg_part(const argument& a) const {
    std::string inner = a.name;
    for (auto& c : inner) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    std::vector<std::string> extras;
    if (root.show_types && a.show_type) extras.push_back(type_name(a.arg_type));
    if (a.choices) extras.push_back("(" + choices_str(*a.choices) + ")");
    if (!extras.empty()) inner += ", " + join(extras, " ");
    if (a.nargs.optional()) {
      if (root.show_defaults && a.default_) inner += "=" + default_display(*a.default_);
      return "[" + inner + "]";
    }
    return "<" + inner + ">";
  }
  std::string args_join(const std::vector<argument>& args) const {
    std::vector<std::string> p;
    for (auto* a : sorted(args)) p.push_back(arg_part(*a));
    return join(p, " ");
  }
  std::string name_part(const std::string& name, const std::vector<argument>& args) const {
    auto aj = args_join(args);
    return name + (aj.empty() ? "" : " " + aj);
  }
  std::string flags_part(const option& o) const { return join(o.sorted_flags(), ", "); }
  std::string type_part(const option& o) const {
    std::string s;
    if (root.show_types && !o.flag) s += std::string(": ") + type_name(o.arg_type);
    if (o.choices) s += " (" + choices_str(*o.choices) + ")";
    return s;
  }
  std::string opt_part(const option& o) const { return flags_part(o) + type_part(o); }

  static std::string dimmed(std::string style, bool on) { return on ? "dim " + std::move(style) : std::move(style); }
  static size_t slen(const spans& s) {
    size_t n = 0;
    for (auto& p : s) n += ulen(p.text);
    return n;
  }
  std::string paint_line(const spans& line) const {
    std::string o;
    for (auto& s : line) o += apply_style(s.text, s.style, color);
    return o;
  }

  // compute alignment column
  void collect(node_ref n, bool on_path, const std::vector<std::string>& rem, int depth, size_t& mx) const {
    mx = std::max(mx, depth * 4 + ulen(name_part(n.name(), node_args(n))));
    for (auto& o : node_opts(n)) mx = std::max(mx, (depth + 1) * 4 + ulen(opt_part(o)));
    if (!n.g || n.g->is_flat_command()) return;
    auto ch = children(*n.g);
    if (on_path && !rem.empty()) {
      for (auto& c : ch)
        if (c.name() == rem[0]) { collect(c, true, {rem.begin() + 1, rem.end()}, depth + 1, mx); break; }
    } else {
      for (auto& c : ch) {
        if (c.g && c.g->fold) mx = std::max(mx, (depth + 1) * 4 + ulen(c.name() + " [...]"));
        else collect(c, false, {}, depth + 1, mx);
      }
    }
  }

  /// Layout is identical to the plain renderer. Styles follow treeparse's help_renderer:
  /// root is dimmed, ancestors of the selected path are dimmed, option defaults are
  /// "bold dim white", and the docstring chevron is dim.
  std::vector<spans> label(spans head, const std::string& help, const std::string& help_style, size_t mx, int depth,
                          bool style_default, const std::string& trailer = "") const {
    std::vector<spans> out;
    size_t nlen = slen(head);
    size_t pad = mx > depth * 4 + nlen ? mx - depth * 4 - nlen : 0;
    bool in_def = false;
    auto paint_help = [&](const std::string& text) {
      spans part;
      if (text.empty()) return part;
      if (!style_default || in_def) {
        part.push_back({text, in_def ? std::string("bold dim white") : help_style});
        return part;
      }
      auto pos = text.find("(default:");
      if (pos == std::string::npos) {
        part.push_back({text, help_style});
        return part;
      }
      size_t start = pos;
      if (start > 0 && text[start - 1] == ' ') --start;
      if (start > 0) part.push_back({text.substr(0, start), help_style});
      part.push_back({text.substr(start), "bold dim white"});
      in_def = true;
      return part;
    };
    auto add_trailer = [&](spans& line) {
      if (!trailer.empty()) line.push_back({trailer, "dim"});
    };
    if (help.empty()) {
      if (pad) head.push_back({std::string(pad, ' '), {}});
      add_trailer(head);
      out.push_back(std::move(head));
      return out;
    }
    auto hl = wrap(help, root.max_width - static_cast<int>(mx + 1));
    spans first = std::move(head);
    if (root.line_connect) {
      std::string bar;
      for (size_t i = 0; i < pad + 1; ++i) bar += "\xe2\x94\x80";
      first.push_back({std::move(bar), colors.connector});
    } else {
      first.push_back({std::string(pad + 1, ' '), {}});
    }
    auto h0 = paint_help(hl[0]);
    first.insert(first.end(), h0.begin(), h0.end());
    out.push_back(std::move(first));
    for (size_t i = 1; i < hl.size(); ++i) {
      spans cont{{std::string(nlen + pad + 1, ' '), {}}};
      auto hi = paint_help(hl[i]);
      cont.insert(cont.end(), hi.begin(), hi.end());
      out.push_back(std::move(cont));
    }
    add_trailer(out.back());
    return out;
  }

  struct tnode {
    std::vector<spans> label;
    std::vector<tnode> kids;
  };

  tnode opt_node(const option& o, size_t mx, int depth, bool is_ancestor) const {
    std::string help = o.help;
    std::optional<value> eff = o.default_;
    if (o.flag && !eff) eff = value(false);
    if (root.show_defaults && eff)
      help += (help.empty() ? "" : " ") + std::string("(default: ") + default_display(*eff) + ")";
    spans head{{flags_part(o), dimmed(colors.option, is_ancestor)}};
    auto tp = type_part(o);
    if (!tp.empty()) head.push_back({std::move(tp), colors.type_color});
    return {label(std::move(head), help, dimmed(colors.option_help, is_ancestor), mx, depth, true), {}};
  }

  std::string doc_of(node_ref n) const {
    if (n.c && !n.c->is_chain()) return n.c->doc;
    if (n.c) {
      std::vector<std::string> p;
      for (auto& s : n.c->chained) if (!s.doc.empty()) p.push_back("[" + s.name + "] " + s.doc);
      return join(p, "\n");
    }
    return "";
  }

  tnode build(node_ref n, bool on_path, const std::vector<std::string>& rem, size_t mx, int depth, int selected) const {
    tnode t;
    bool is_root = depth == 0;
    bool is_ancestor = is_root || depth < selected;
    bool groupish = !is_root && n.g && !n.g->is_flat_command();
    std::string help = n.help();
    if (n.g && !n.g->default_.empty())
      help += (help.empty() ? "" : " ") + std::string("(default: ") + n.g->default_ + ")";
    auto doc = doc_of(n);
    spans head{{n.name(), dimmed(is_root ? colors.app : groupish ? colors.group : colors.command, is_ancestor)}};
    auto aj = args_join(node_args(n));
    if (!aj.empty()) {
      head.push_back({" ", {}});
      head.push_back({aj, dimmed(colors.argument, is_ancestor)});
    }
    std::string help_style = dimmed((is_root || !on_path) ? colors.normal_help : colors.requested_help, is_ancestor);
    t.label = label(std::move(head), help, help_style, mx, depth, false,
                    (!doc.empty() && !verbose) ? " \xe2\x96\xbc" : "");
    if (verbose && !doc.empty()) {
      size_t indent = mx - depth * 4 + 1;
      std::istringstream is(doc);
      std::string l;
      while (std::getline(is, l))
        if (l.find_first_not_of(" \t") != std::string::npos)
          t.label.push_back(spans{{std::string(indent, ' '), {}}, {std::move(l), "dim italic"}});
    }
    auto opts = node_opts(n);
    bool opt_ancestor = depth < selected;
    for (auto* o : sorted(opts)) t.kids.push_back(opt_node(*o, mx, depth + 1, opt_ancestor));
    if (!n.g || n.g->is_flat_command()) return t;
    auto ch = children(*n.g);
    if (on_path && !rem.empty()) {
      for (auto& c : ch)
        if (c.name() == rem[0]) {
          t.kids.push_back(build(c, true, {rem.begin() + 1, rem.end()}, mx, depth + 1, selected));
          break;
        }
    } else {
      for (auto& c : ch) {
        if (c.g && c.g->fold) {
          spans folded{{c.name() + " [...]", colors.group}};
          t.kids.push_back({label(std::move(folded), c.help(), colors.normal_help, mx, depth + 1, false), {}});
        } else {
          t.kids.push_back(build(c, false, {}, mx, depth + 1, selected));
        }
      }
    }
    return t;
  }

  void emit(const tnode& t, const std::string& prefix, std::ostringstream& os) const {
    for (size_t i = 0; i < t.kids.size(); ++i) {
      bool last = i + 1 == t.kids.size();
      auto& k = t.kids[i];
      os << apply_style(prefix, colors.guide, color)
         << apply_style(last ? "\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80 " : "\xe2\x94\x9c\xe2\x94\x80\xe2\x94\x80 ", colors.guide, color)
         << paint_line(k.label[0]) << "\n";
      std::string cont = prefix + (last ? "    " : "\xe2\x94\x82   ");
      for (size_t j = 1; j < k.label.size(); ++j)
        os << apply_style(cont, colors.guide, color) << paint_line(k.label[j]) << "\n";
      emit(k, cont, os);
    }
  }

  std::string render(const std::vector<std::string>& path) const {
    const group* cur = &root;
    node_ref curn{&root, nullptr};
    std::vector<std::string> eff;
    for (auto& p : path) {
      if (!curn.g) break;
      bool found = false;
      for (auto& c : children(*curn.g))
        if (c.name() == p) { curn = c; found = true; break; }
      if (!found) break;
      eff.push_back(p);
    }
    (void)cur;
    std::string path_str = join(eff, " ");
    if (!path_str.empty()) path_str += " ";
    if (eff.size() < path.size()) path_str += "[ARGS...] ";
    std::string flags = std::string("  (--json, -j, --help, -h, --hv, --stub") +
                        (root.version.empty() ? "" : ", --version, -V") + ")";
    std::string usage = "Usage: " + root.name + " " + path_str + "..." + flags;
    std::ostringstream os;
    os << apply_style(std::string_view(usage).substr(0, usage.size() - flags.size()), "bold", color)
       << apply_style(flags, "bold rgb(45,45,45)", color) << "\n";
    os << apply_style(std::string("Description: ") + curn.help(), colors.requested_help, color) << "\n";
    size_t mx = 0;
    collect({&root, nullptr}, true, eff, 0, mx);
    auto t = build({&root, nullptr}, true, eff, mx, 0, static_cast<int>(eff.size()));
    for (auto& l : t.label) os << paint_line(l) << "\n";
    emit(t, "", os);
    return os.str();
  }
};

// ---- validation
inline std::vector<declared> to_decl(const std::vector<argument>& a, const std::vector<option>& o) {
  std::vector<declared> d;
  for (auto& x : a) d.push_back({x.get_dest(), x.arg_type, x.nargs.list()});
  for (auto& x : o) d.push_back({x.get_dest(), x.effective_type(), x.nargs.list()});
  return d;
}

inline void check_defs(const std::string& where, const std::vector<argument>& args, const std::vector<option>& opts,
                       std::vector<std::string>& errs) {
  auto in = [](const value& v, const std::vector<value>& ch) {
    for (auto& c : ch) if (c.text == v.text) return true;
    return false;
  };
  for (auto& a : args)
    if (a.choices && a.default_ && !in(*a.default_, *a.choices))
      errs.push_back("Default value " + a.default_->display() + " not in choices [" + choices_str(*a.choices) +
                     "] for argument '" + a.name + "' in " + where);
  for (auto& o : opts) {
    std::string f = o.flags.empty() ? "?" : o.flags[0];
    if (o.flags.empty()) errs.push_back("option without flags in " + where);
    if (o.choices && o.default_ && !in(*o.default_, *o.choices))
      errs.push_back("Default value " + o.default_->display() + " not in choices [" + choices_str(*o.choices) +
                     "] for option '" + f + "' in " + where);
    if (o.required && o.default_)
      errs.push_back("option '" + f + "' in " + where + ": required=true is contradicted by a default");
    if (o.flag && o.required) errs.push_back("option '" + f + "' in " + where + ": flag=true is incompatible with required=true");
    if (o.flag && !o.nargs.none()) errs.push_back("option '" + f + "' in " + where + ": flag=true is incompatible with nargs");
  }
}

inline void validate_cmd(const std::string& path, const callback& cb, const std::vector<argument>& args,
                         const std::vector<option>& opts, std::vector<std::string>& errs) {
  check_defs("command '" + path + "'", args, opts, errs);
  std::set<std::string> seen;
  for (auto& d : to_decl(args, opts))
    if (!seen.insert(d.dest).second) errs.push_back("command '" + path + "': duplicate dest '" + d.dest + "'");
  if (!cb) { errs.push_back("command '" + path + "' has no callback"); return; }
  auto probs = cb.check(to_decl(args, opts));
  if (probs.empty()) return;
  std::vector<std::string> cli_parts;
  for (auto& d : to_decl(args, opts))
    cli_parts.push_back(d.dest + " (" + (d.list ? std::string("list[") + type_name(d.arg_type) + "]" : type_name(d.arg_type)) + ")");
  std::string m = "[CLI DEFINITION ERROR] command '" + path + "': parameter mismatch\n\n";
  m += "  callback : " + (cb.name.empty() ? std::string("<nullary>") : cb.name) + " { " + join(cb.fields, ", ") + " }\n";
  m += "  CLI      : " + (cli_parts.empty() ? std::string("(none)") : join(cli_parts, ", ")) + "\n\n";
  for (auto& p : probs) m += "    - " + p + "\n";
  m += "\n  Every callback field name must match exactly one argument/option dest, with a matching type.";
  errs.push_back(m);
}

inline void validate_group(const group& g, const std::string& path, std::vector<argument> ia, std::vector<option> io,
                           std::vector<std::string>& errs) {
  check_defs("group '" + path + "'", g.arguments, g.options, errs);
  std::vector<option> inh;
  for (auto& o : io) if (o.inherit) inh.push_back(o);
  std::vector<argument> ea = ia;
  ea.insert(ea.end(), g.arguments.begin(), g.arguments.end());
  std::vector<option> eo = inh;
  eo.insert(eo.end(), g.options.begin(), g.options.end());
  if (g.is_flat()) {
    if (g.callback) validate_cmd(path, g.callback, ea, eo, errs);
    return;
  }
  std::set<std::string> names;
  for (auto& c : children(g))
    if (!names.insert(c.name()).second) errs.push_back("group '" + path + "': duplicate child name '" + c.name() + "'");
  if (!g.default_.empty() && !std::any_of(g.commands.begin(), g.commands.end(), [&](auto& c) { return c.name == g.default_; }))
    errs.push_back("group '" + path + "': default '" + g.default_ + "' is not a direct child command");
  std::vector<option> eo_inh;
  for (auto& o : eo) if (o.inherit) eo_inh.push_back(o);
  for (auto& s : g.subgroups) validate_group(s, path + " " + s.name, ea, eo, errs);
  for (auto& c : g.commands) {
    std::string cp = path + " " + c.name;
    if (c.is_chain()) {
      std::set<std::string> dests;
      for (auto& d : to_decl(eff_args(c), eff_opts(c)))
        if (!dests.insert(d.dest).second) errs.push_back("Conflicting dest '" + d.dest + "' in chain '" + cp + "'");
      for (auto& s : c.chained) {
        auto a = ea; a.insert(a.end(), s.arguments.begin(), s.arguments.end());
        auto o = eo_inh; o.insert(o.end(), s.options.begin(), s.options.end());
        validate_cmd(cp + " > " + s.name, s.callback, a, o, errs);
      }
    } else {
      auto a = ea; a.insert(a.end(), c.arguments.begin(), c.arguments.end());
      auto o = eo_inh; o.insert(o.end(), c.options.begin(), c.options.end());
      validate_cmd(cp, c.callback, a, o, errs);
    }
  }
}

// ---- argument wiring / parsing (self-contained)
struct slot {
  std::vector<std::string> v;
  int count = 0;
  int flag_count = 0;
};

struct wiring {
  std::map<std::pair<const void*, std::string>, slot> slots;

  void collect(const void* owner, const std::vector<argument>& args, const std::vector<option>& opts, values& out) {
    for (auto& a : args) {
      auto& sl = slots[{owner, a.get_dest()}];
      if (sl.count > 0) out[a.get_dest()] = sl.v;
      else if (a.default_) out[a.get_dest()] = {a.default_->text};
    }
    for (auto& o : opts) {
      auto& sl = slots[{owner, o.get_dest()}];
      if (o.flag) out[o.get_dest()] = {sl.flag_count > 0 ? "true" : (o.default_ ? o.default_->text : "false")};
      else if (sl.count > 0) out[o.get_dest()] = sl.v;
      else if (o.default_) out[o.get_dest()] = {o.default_->text};
    }
  }
};

/// Validate one raw value against a declared type and its choices, mirroring CLI11 checks.
inline void check_value(type t, const std::optional<std::vector<value>>& choices, const std::string& s) {
  if (choices) {
    bool ok = false;
    for (auto& c : *choices) if (c.text == s) { ok = true; break; }
    if (!ok) throw std::invalid_argument("Value '" + s + "' is not one of the allowed choices");
  }
  if (t == type::int_) convert<long long>(s);
  else if (t == type::float_) convert<double>(s);
  else if (t == type::bool_) to_bool(s);
}

inline int arg_min(const argument& a) {
  if (a.nargs.is("+")) return 1;
  if (auto n = std::get_if<int>(&a.nargs.v)) return *n;
  if (a.nargs.optional()) return 0;  // "?" or "*"
  return a.default_ ? 0 : 1;
}
inline int arg_max(const argument& a) {
  if (a.nargs.is("*") || a.nargs.is("+")) return INT_MAX;
  if (auto n = std::get_if<int>(&a.nargs.v)) return *n;
  return 1;
}
inline int opt_min(const option& o) {
  if (o.flag) return 0;
  if (o.nargs.is("+")) return 1;
  if (auto n = std::get_if<int>(&o.nargs.v)) return *n;
  return o.nargs.optional() ? 0 : 1;
}
inline int opt_max(const option& o) {
  if (o.flag) return 0;
  if (o.nargs.is("*") || o.nargs.is("+")) return INT_MAX;
  if (auto n = std::get_if<int>(&o.nargs.v)) return *n;
  return 1;
}
inline bool looks_like_option(const std::string& s) {
  if (s.size() < 2 || s[0] != '-') return false;
  if (s[1] == '.') return false;                                                  // negative number
  if (std::isdigit(static_cast<unsigned char>(s[1]))) return false;               // negative number
  return true;
}

struct node_view {
  node_ref n;
  std::vector<argument> args;  // sort_key order == positional order
  std::vector<option> opts;
  std::vector<int> filled;
};

/// Parse argv against the tree, filling w.slots; returns the resolved path (root..leaf).
/// Throws std::invalid_argument on any parse/validation error (caller prints the hint).
inline std::vector<node_ref> parse(const group& root, const std::vector<std::string>& argv, wiring& w) {
  auto owner_of = [](node_ref n) { return n.g ? static_cast<const void*>(n.g) : static_cast<const void*>(n.c); };
  std::vector<node_view> path;
  auto push = [&](node_ref n) {
    node_view v{n, {}, {}, {}};
    auto nargs = node_args(n);  // keep alive: sorted() returns pointers into it
    for (auto* a : sorted(nargs)) v.args.push_back(*a);
    v.opts = node_opts(n);
    v.filled.assign(v.args.size(), 0);
    path.push_back(std::move(v));
  };
  push({&root, nullptr});

  bool end_opts = false;
  for (size_t i = 0; i < argv.size(); ++i) {
    const std::string tok = argv[i];
    if (!end_opts && tok == "--") { end_opts = true; continue; }

    if (!end_opts && tok.size() > 1 && tok[0] == '-') {  // option
      std::string name = tok, inl;
      bool has_inl = false;
      if (auto eq = tok.find('='); eq != std::string::npos) { name = tok.substr(0, eq); inl = tok.substr(eq + 1); has_inl = true; }
      const option* opt = nullptr;
      const void* owner = nullptr;
      for (size_t k = path.size(); k-- > 0;) {  // deepest first
        auto& v = path[k];
        bool deepest = (k + 1 == path.size());
        for (auto& o : v.opts) {
          if (std::find(o.flags.begin(), o.flags.end(), name) == o.flags.end()) continue;
          if (deepest || o.inherit) { opt = &o; owner = owner_of(v.n); }
          break;
        }
        if (opt) break;
      }
      if (!opt) throw std::invalid_argument("Unrecognized option '" + name + "'");
      auto& sl = w.slots[{owner, opt->get_dest()}];
      if (opt->flag) {
        if (has_inl) throw std::invalid_argument("Flag '" + name + "' does not take a value");
        ++sl.flag_count;
        sl.count = sl.flag_count;
        continue;
      }
      std::vector<std::string> vals;
      if (has_inl) vals.push_back(inl);
      int mx = opt_max(*opt);
      size_t j = i + 1;
      while (static_cast<int>(vals.size()) < mx && j < argv.size() && !looks_like_option(argv[j])) {
        vals.push_back(argv[j]);
        ++j;
      }
      if (static_cast<int>(vals.size()) < opt_min(*opt))
        throw std::invalid_argument("Option '" + name + "' requires a value");
      for (auto& s : vals) check_value(opt->effective_type(), opt->choices, s);
      if (mx == 1) sl.v = vals;
      else for (auto& s : vals) sl.v.push_back(s);
      sl.count += static_cast<int>(vals.size());
      i = j - 1;
      continue;
    }

    {  // subcommand?
      node_ref child;
      bool is_child = false;
      if (path.back().n.g)
        for (auto& c : children(*path.back().n.g))
          if (c.name() == tok) { child = c; is_child = true; break; }
      if (is_child) { push(child); continue; }
    }

    {  // positional
      auto& v = path.back();
      bool placed = false;
      for (size_t k = 0; k < v.args.size() && !placed; ++k) {
        if (v.filled[k] >= arg_max(v.args[k])) continue;
        const argument& a = v.args[k];
        check_value(a.arg_type, a.choices, tok);
        auto& sl = w.slots[{owner_of(v.n), a.get_dest()}];
        sl.v.push_back(tok);
        ++sl.count;
        ++v.filled[k];
        placed = true;
      }
      if (!placed) throw std::invalid_argument("Too many arguments: unexpected '" + tok + "'");
    }
  }

  for (auto& v : path) {  // required checks
    for (size_t k = 0; k < v.args.size(); ++k)
      if (v.filled[k] < arg_min(v.args[k]))
        throw std::invalid_argument("Argument '" + v.args[k].name + "' is required");
    for (auto& o : v.opts) {
      if (!o.required) continue;
      if (w.slots[{owner_of(v.n), o.get_dest()}].count == 0)
        throw std::invalid_argument("Option '" + (o.flags.empty() ? std::string("?") : o.flags[0]) + "' is required");
    }
  }

  std::vector<node_ref> out;
  for (auto& v : path) out.push_back(v.n);
  return out;
}

inline bool is_child(const group& g, const std::string& tok) {
  for (auto& c : children(g)) if (c.name() == tok) return true;
  return false;
}

/// Insert group defaults: `tool grp foo` -> `tool grp <default> foo`.
inline std::vector<std::string> apply_defaults(const group& root, std::vector<std::string> argv) {
  node_ref n{&root, nullptr};
  size_t i = 0;
  while (n.g && !n.g->is_flat()) {
    // skip this group's own options (and their single value)
    while (i < argv.size() && argv[i].size() > 1 && argv[i][0] == '-') {
      bool takes = false;
      for (auto& o : n.g->options)
        for (auto& f : o.flags) if (f == argv[i] && !o.flag) takes = true;
      i += takes ? 2 : 1;
    }
    if (i < argv.size() && is_child(*n.g, argv[i])) {
      for (auto& c : children(*n.g)) if (c.name() == argv[i]) { n = c; break; }
      ++i;
      continue;
    }
    if (!n.g->default_.empty()) {
      argv.insert(argv.begin() + static_cast<long>(i), n.g->default_);
      for (auto& c : children(*n.g)) if (c.name() == n.g->default_) { n = c; break; }
      ++i;
      continue;
    }
    break;
  }
  return argv;
}

}  // namespace detail

// ---------------------------------------------------------------- group methods
inline std::string group::json() const { return detail::json_group(*this, true); }

inline std::string group::help_text(const std::vector<std::string>& path, bool verbose, bool color) const {
  detail::renderer r{*this, verbose, color};
  return r.render(path);
}

inline std::string group::stub_text() const {
  std::string head = help.empty() ? name : name + " \xe2\x80\x94 " + help;
  return head + "\n\nThis is a CLI toolbox. Discover its commands and\nfull schema on demand:\n  " + name +
         " -h   # command tree\n  " + name + " -j   # machine-readable JSON schema";
}

inline std::vector<std::string> group::validate() const {
  std::vector<std::string> errs;
  detail::validate_group(*this, name, {}, {}, errs);
  return errs;
}

inline int group::run(int argc, const char* const* argv) {
  std::vector<std::string> a;
  for (int i = 1; i < argc; ++i) a.emplace_back(argv[i]);
  return run(std::move(a));
}

inline int group::run(std::vector<std::string> argv, std::ostream& out, std::ostream& err) {
  const bool color = detail::color_enabled(out);
  auto errs = validate();
  if (!errs.empty()) {
    for (auto& e : errs) err << "Error: " << e << "\n";
    return 1;
  }
  auto has = [&](std::initializer_list<const char*> fl) {
    return std::any_of(argv.begin(), argv.end(), [&](auto& a) {
      return std::any_of(fl.begin(), fl.end(), [&](const char* f) { return a == f; });
    });
  };

  // non-option tokens before the first built-in flag: the path the user typed
  auto node_path = [&] {
    std::vector<std::string> p;
    for (auto& a : argv) {
      if (a == "--help" || a == "-h" || a == "--hv" || a == "--json" || a == "-j" || a == "--stub") break;
      if (!a.empty() && a[0] != '-') p.push_back(a);
    }
    return p;
  };

  auto hint = [&](const std::string& msg, const std::vector<std::string>& typed) {
    std::vector<std::string> p;
    for (auto& t : typed) { if (!t.empty() && t[0] == '-') break; p.push_back(t); }
    // keep only the prefix that names real nodes
    detail::node_ref n{this, nullptr};
    std::vector<std::string> real;
    for (auto& t : p) {
      if (!n.g) break;
      bool f = false;
      for (auto& c : detail::children(*n.g)) if (c.name() == t) { n = c; f = true; break; }
      if (!f) break;
      real.push_back(t);
    }
    std::string path = name + (real.empty() ? "" : " " + detail::join(real, " "));
    err << "Error: " << msg << "\n\nRediscover the current schema, then retry from that output:\n  " << name
        << " -j   # machine-readable JSON schema\n  " << path << " -h   # command tree for this path\n";
  };

  if (has({"--version", "-V"})) {
    if (!version.empty()) out << version << "\n";
    return 0;
  }
  bool h = has({"--help", "-h"}), hv = has({"--hv"}), j = has({"--json", "-j"}), st = has({"--stub"});
  if (st) { out << stub_text() << "\n"; return 0; }
  if (j) {
    auto p = node_path();
    if (p.empty()) { out << json() << "\n"; return 0; }
    detail::node_ref n{this, nullptr};  // `path -j` scopes the schema to that subtree
    for (auto& t : p) {
      bool found = false;
      if (n.g)
        for (auto& c : detail::children(*n.g)) if (c.name() == t) { n = c; found = true; break; }
      if (!found) { hint("Unknown path '" + detail::join(p, " ") + "'", argv); return 1; }
    }
    out << detail::json_node(n) << "\n";
    return 0;
  }
  if (h || hv) { out << help_text(node_path(), hv, color); return 0; }

  auto args = detail::apply_defaults(*this, argv);

  // parse into the resolved path + per-dest raw values
  detail::wiring w;
  std::vector<detail::node_ref> path;
  try {
    path = detail::parse(*this, args, w);
  } catch (const std::exception& e) {
    hint(e.what(), args);
    return 1;
  }

  auto leaf = path.back();
  bool runnable = leaf.c || (leaf.g && leaf.g->is_flat_command());
  if (!runnable) {
    std::vector<std::string> p;
    for (size_t i = 1; i < path.size(); ++i) p.push_back(path[i].name());
    out << help_text(p, false, color);
    return 0;
  }
  values vals;
  for (size_t i = 0; i < path.size(); ++i) {
    auto n = path[i];
    bool is_leaf = i + 1 == path.size();
    const void* owner = n.g ? static_cast<const void*>(n.g) : static_cast<const void*>(n.c);
    auto opts = detail::node_opts(n);
    if (!is_leaf) {
      std::vector<option> keep;
      for (auto& o : opts) if (o.inherit) keep.push_back(o);
      opts = keep;
    }
    w.collect(owner, detail::node_args(n), opts, vals);
  }
  try {
    if (leaf.g) leaf.g->callback.invoke(vals);
    else if (leaf.c->is_chain()) for (auto& s : leaf.c->chained) s.callback.invoke(vals);
    else leaf.c->callback.invoke(vals);
  } catch (const std::invalid_argument& e) {
    hint(e.what(), args);
    return 1;
  }
  return 0;
}

}  // namespace tp
