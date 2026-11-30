/*
 * SPDX-License-Identifier: MIT
 */

/**
 * @file
 * @brief C++ interface: typed trees, checked at compile time, a tree that owns
 *        its pool, and member functions as leaves.
 *
 * Header-only, on top of the C library, C++14 or later. Nothing here
 * allocates, it builds with and without exceptions, and it needs no C++
 * standard library beyond `<cstddef>` and `<cstdint>` (so Zephyr's minimal one is
 * enough).
 *
 * @code{.cpp}
 * class Board {
 * public:
 *	orchard_status button(int32_t arg, uint32_t *state);
 *	orchard_status led_on(int32_t arg, uint32_t *state);
 * };
 *
 * constexpr orchard_leaf_def leaves[] = {
 *	{"button", orchard::member_leaf<Board, &Board::button>, nullptr, nullptr, nullptr, 0},
 *	{"led_on", orchard::member_leaf<Board, &Board::led_on>, nullptr, nullptr, nullptr, 0},
 * };
 *
 * // Checked by the compiler: a misspelled leaf name does not build
 * constexpr auto plan = orchard::compile(leaves,
 *	orchard::sequence(orchard::condition("button", 0), orchard::action("led_on", 1)));
 *
 * Board board;
 * orchard::Tree<16> tree(leaves, &board);
 * tree.load(plan);
 * tree.tick();
 * @endcode
 */

#ifndef ORCHARD_ORCHARD_HPP_
#define ORCHARD_ORCHARD_HPP_

#if !defined(__cplusplus) || (__cplusplus < 201402L && !(defined(_MSVC_LANG) && _MSVC_LANG >= 201402L))
#error "orchard.hpp needs C++14 or later"
#endif

#include <cstddef>
#include <cstdint>

#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)
#define ORCHARD_HPP_EXCEPTIONS 1
#include <exception>
#endif

#include <orchard/orchard.h>
#include <orchard/orchard_json.h>
#include <orchard/orchard_port.h>

/** @brief C++ interface: trees written as nested calls and checked at compile time. */
namespace orchard {

/*
 * Tree descriptions: values that describe a tree, made by sequence(),
 * action() and the other functions below, and turned into nodes by compile().
 */

/** @brief An action or a condition. Made by action() and condition(). */
struct Leaf {
	const char *name; /**< name in the leaf table */
	int32_t arg;      /**< argument passed to the leaf */
	bool condition;   /**< reported as "condition" instead of "action" */
	/** @brief Number of nodes. */
	static constexpr std::size_t size() { return 1; }
};

/** @brief A wait node. Made by wait(). */
struct Wait {
	int32_t ms; /**< duration, must be >= 0 */
	/** @brief Number of nodes. */
	static constexpr std::size_t size() { return 1; }
};

namespace detail {

/* <type_traits> and <tuple> are not in every embedded C++ library: what is needed is here */
template <bool B> struct bool_constant {
	static constexpr bool value = B;
};

template <class T> struct is_node : bool_constant<false> {};
template <> struct is_node<Leaf> : bool_constant<true> {};
template <> struct is_node<Wait> : bool_constant<true> {};

/* The children of a composite: head, then the others */
template <class... C> struct List {};
template <class H, class... T> struct List<H, T...> {
	H head;
	List<T...> tail;
};

constexpr List<> make_list() { return {}; }
template <class H, class... T> constexpr List<H, T...> make_list(H head, T... tail)
{
	return {head, make_list(tail...)};
}

constexpr std::size_t sum() { return 0; }
template <class... Rest> constexpr std::size_t sum(std::size_t first, Rest... rest)
{
	return first + sum(rest...);
}

} // namespace detail

template <int Type, class... Children> struct Composite;

namespace detail {

template <int Type, class... C> struct is_node<Composite<Type, C...>> : bool_constant<true> {};

template <class... C> struct all_nodes : bool_constant<true> {};
template <class C, class... Rest>
struct all_nodes<C, Rest...> : bool_constant<is_node<C>::value && all_nodes<Rest...>::value> {};

} // namespace detail

/** @brief A composite or an invert node with its children. Made by sequence() and the others. */
template <int Type, class... Children> struct Composite {
	/* Here and not in sequence() etc., so that it is the first error */
	static_assert(detail::all_nodes<Children...>::value, "children must be tree nodes");

	detail::List<Children...> children; /**< the children, in tick order */
	/** @brief Number of nodes, this one included. */
	static constexpr std::size_t size() { return 1 + detail::sum(Children::size()...); }
};

/** @brief `sequence` node with one or more children. */
template <class C, class... Cs>
constexpr Composite<ORCHARD_SEQUENCE, C, Cs...> sequence(C child, Cs... children)
{
	return {detail::make_list(child, children...)};
}

/** @brief `fallback` node with one or more children. */
template <class C, class... Cs>
constexpr Composite<ORCHARD_FALLBACK, C, Cs...> fallback(C child, Cs... children)
{
	return {detail::make_list(child, children...)};
}

/** @brief `reactive_sequence` node with one or more children. */
template <class C, class... Cs>
constexpr Composite<ORCHARD_REACTIVE_SEQUENCE, C, Cs...> reactive_sequence(C child, Cs... children)
{
	return {detail::make_list(child, children...)};
}

/** @brief `reactive_fallback` node with one or more children. */
template <class C, class... Cs>
constexpr Composite<ORCHARD_REACTIVE_FALLBACK, C, Cs...> reactive_fallback(C child, Cs... children)
{
	return {detail::make_list(child, children...)};
}

/** @brief `invert` node: exactly one child, by its signature. */
template <class C> constexpr Composite<ORCHARD_INVERT, C> invert(C child)
{
	return {detail::make_list(child)};
}

/** @brief `wait` node, RUNNING for `ms` milliseconds. */
constexpr Wait wait(int32_t ms) { return Wait{ms}; }

/** @brief `action` node calling the leaf registered as `name`. */
constexpr Leaf action(const char *name, int32_t arg = 0) { return Leaf{name, arg, false}; }

/** @brief `condition` node calling the leaf registered as `name`. */
constexpr Leaf condition(const char *name, int32_t arg = 0) { return Leaf{name, arg, true}; }

/** @brief Index meaning "no node" or "no leaf" in a PlanEntry. */
constexpr std::size_t none = static_cast<std::size_t>(-1);

/** @brief One node of a Plan, with links as indexes into the plan. */
struct PlanEntry {
	uint8_t type;      /**< enum orchard_node_type */
	uint8_t flags;     /**< ORCHARD_FLAG_* */
	int32_t arg;       /**< leaf argument or wait duration */
	std::size_t child; /**< first child, or #none */
	std::size_t next;  /**< next sibling, or #none */
	std::size_t leaf;  /**< index in the leaf table, or #none */
};

/**
 * @brief The nodes of a tree in pre-order, made by compile() and loaded with
 *        Tree::load().
 *
 * A plan holds no pointers to nodes, so it can be computed by the compiler
 * and kept in flash.
 */
template <std::size_t N> struct Plan {
	PlanEntry entries[N];           /**< the nodes, the root first */
	const orchard_leaf_def *leaves; /**< the leaf table the names were resolved in */
	const char *err;                /**< first error, nullptr if none */
	const char *err_name;           /**< leaf name for "unknown leaf name", else nullptr */

	/** @brief Number of nodes. */
	static constexpr std::size_t size() { return N; }
	/** @brief True if the tree has no error and can be loaded. */
	constexpr bool ok() const { return err == nullptr; }
};

namespace detail {

/*
 * Failed checks call one of these. They are not constexpr, so when compile()
 * is evaluated by the compiler, a failed check stops the build with the name
 * of the function in the message. At run time they do nothing.
 */
inline void unknown_leaf_name() {}
inline void leaf_needs_a_name() {}
inline void wait_needs_ms_at_least_zero() {}

constexpr bool str_eq(const char *a, const char *b)
{
	while (*a != '\0' && *a == *b) {
		++a;
		++b;
	}
	return *a == *b;
}

template <std::size_t N> struct Emitter {
	Plan<N> plan;
	std::size_t cursor;
	const orchard_leaf_def *leaves;
	std::size_t num_leaves;
};

template <std::size_t N> constexpr void fail(Emitter<N> &e, const char *msg, const char *name)
{
	if (e.plan.err == nullptr) {
		e.plan.err = msg;
		e.plan.err_name = name;
	}
}

template <std::size_t N> constexpr std::size_t add(Emitter<N> &e, uint8_t type, uint8_t flags, int32_t arg)
{
	const std::size_t i = e.cursor++;

	e.plan.entries[i] = PlanEntry{type, flags, arg, none, none, none};
	return i;
}

template <std::size_t N> constexpr std::size_t emit(Emitter<N> &e, const Leaf &leaf);
template <std::size_t N> constexpr std::size_t emit(Emitter<N> &e, const Wait &wait);
template <std::size_t N, int Type, class... C>
constexpr std::size_t emit(Emitter<N> &e, const Composite<Type, C...> &node);

template <std::size_t N> constexpr std::size_t emit(Emitter<N> &e, const Leaf &leaf)
{
	const std::size_t i =
		add(e, ORCHARD_LEAF, leaf.condition ? ORCHARD_FLAG_CONDITION : 0, leaf.arg);

	if (leaf.name == nullptr) {
		leaf_needs_a_name();
		fail(e, "leaf needs a \"name\"", nullptr);
		return i;
	}
	for (std::size_t k = 0; k < e.num_leaves; k++) {
		if (str_eq(leaf.name, e.leaves[k].name)) {
			e.plan.entries[i].leaf = k;
			return i;
		}
	}
	unknown_leaf_name();
	fail(e, "unknown leaf name", leaf.name);
	return i;
}

template <std::size_t N> constexpr std::size_t emit(Emitter<N> &e, const Wait &wait)
{
	if (wait.ms < 0) {
		wait_needs_ms_at_least_zero();
		fail(e, "wait needs \"ms\" >= 0", nullptr);
	}
	return add(e, ORCHARD_WAIT, 0, wait.ms);
}

template <std::size_t N> constexpr void emit_children(Emitter<N> &, std::size_t, bool, const List<> &) {}

/*
 * Each child, with its whole subtree, before the next one: the nodes come out
 * in pre-order. `prev` is the parent for the first child, else the previous
 * sibling.
 */
template <std::size_t N, class H, class... T>
constexpr void emit_children(Emitter<N> &e, std::size_t prev, bool first, const List<H, T...> &list)
{
	const std::size_t id = emit(e, list.head);

	if (first) {
		e.plan.entries[prev].child = id;
	} else {
		e.plan.entries[prev].next = id;
	}
	emit_children(e, id, false, list.tail);
}

template <std::size_t N, int Type, class... C>
constexpr std::size_t emit(Emitter<N> &e, const Composite<Type, C...> &node)
{
	const std::size_t i = add(e, Type, 0, 0);

	emit_children(e, i, true, node.children);
	return i;
}

} // namespace detail

/**
 * @brief Turn a tree description into a Plan, resolving leaf names in `leaves`.
 *
 * In a `constexpr` variable the compiler does all the checks: an unknown leaf
 * name or a negative wait stops the build (the message names
 * `unknown_leaf_name` or `wait_needs_ms_at_least_zero`). At run time the
 * same checks set Plan::err instead.
 */
template <class Spec>
constexpr Plan<Spec::size()> compile(const orchard_leaf_def *leaves, std::size_t num_leaves,
				     const Spec &spec)
{
	static_assert(detail::is_node<Spec>::value, "compile() needs a tree description");
	detail::Emitter<Spec::size()> e{{}, 0, leaves, num_leaves};

	e.plan.leaves = leaves;
	detail::emit(e, spec);
	return e.plan;
}

/** @brief compile() with the leaf table as an array. */
template <class Spec, std::size_t L>
constexpr Plan<Spec::size()> compile(const orchard_leaf_def (&leaves)[L], const Spec &spec)
{
	return compile(leaves, L, spec);
}

/** @brief Result of Tree::build() and Tree::load(): true if there was an error. */
struct Error {
	const char *msg = nullptr;  /**< what went wrong, nullptr if nothing */
	const char *name = nullptr; /**< the leaf name, for "unknown leaf name" */
	/** @brief True if there was an error. */
	constexpr explicit operator bool() const { return msg != nullptr; }
};

/**
 * @brief A behavior tree with a pool of `N` nodes, owned by the object.
 *
 * The constructor calls orchard_init(). A tree is neither copyable nor
 * movable: the nodes point into the pool. get() gives the C tree for the C
 * API (orchard_print(), orchard_mgmt_attach(), ...).
 */
template <std::size_t N> class Tree {
	static_assert(N > 0, "a tree needs at least one node");

public:
	/**
	 * @param leaves Leaf table, used by JSON files and build(). Must outlive the tree.
	 * @param user   Passed to every leaf.
	 * @param now_ms Clock for wait nodes.
	 */
	template <std::size_t L>
	constexpr explicit Tree(const orchard_leaf_def (&leaves)[L], void *user = nullptr,
				orchard_time_t (*now_ms)(void) = orchard_port_now_ms) noexcept
		/*
		 * What orchard_init() does, but constexpr: a Tree with static
		 * storage is initialized by the compiler, so it needs no static
		 * constructors and no guard for function-local statics (neither
		 * is in Zephyr's minimal C++ library).
		 */
		: pool_{}, tree_{pool_, N, 0, nullptr, leaves, L, user, now_ms, 0, 0, nullptr, 0, nullptr, nullptr,
				       nullptr, 0, 0, nullptr,
				       /* now, step_ms, seed, rng: seeded on first use */
				       0, 0, 0, {0, 0, 0, 0}
#if ORCHARD_PVEC
				       , nullptr, 0, 0
#endif
#if ORCHARD_NODE_IDS
				       , nullptr, 0
#endif
#if ORCHARD_TRACE
				       , nullptr, 0, 0, 0, 0, 0
#endif
#if ORCHARD_STATS
				       , nullptr, 0, 0
#endif
		  }
	{
	}

	Tree(const Tree &) = delete;
	Tree &operator=(const Tree &) = delete;

	/** @brief Load a plan made by compile(). The pool size is checked at compile time. */
	template <std::size_t M> Error load(const Plan<M> &plan) noexcept
	{
		static_assert(M <= N, "the tree does not fit in this Tree's pool");
		orchard_clear(&tree_);
		if (!plan.ok()) {
			return Error{plan.err, plan.err_name};
		}
		for (std::size_t i = 0; i < M; i++) {
			const PlanEntry &e = plan.entries[i];
			orchard_node &n = pool_[i];

			n = orchard_node{};
			n.child = (e.child == none) ? nullptr : &pool_[e.child];
			n.next = (e.next == none) ? nullptr : &pool_[e.next];
			n.leaf = (e.leaf == none) ? nullptr : &plan.leaves[e.leaf];
			n.arg = e.arg;
			n.type = e.type;
			n.flags = e.flags;
			n.status = ORCHARD_IDLE;
		}
		tree_.used = M;
		tree_.root = &pool_[0];
		{
			const char *name = nullptr;

			if (orchard_init_nodes(&tree_, &name) != 0) {
				orchard_clear(&tree_);
				return Error{"leaf init failed", name};
			}
		}
		return Error{};
	}

	/** @brief Build a tree description at run time, with this tree's leaf table. */
	template <class Spec> Error build(const Spec &spec) noexcept
	{
		static_assert(Spec::size() <= N, "the tree does not fit in this Tree's pool");
		return load(compile(tree_.leaves, tree_.num_leaves, spec));
	}

	/** @brief orchard_load_json(). @return 0, or -1 with `err` set. */
	int load_json(const char *json, std::size_t len, orchard_json_error *err = nullptr) noexcept
	{
		return orchard_load_json(&tree_, json, len, err);
	}

	/** @brief orchard_load_json_file() with a buffer array. */
	template <std::size_t B>
	int load_json_file(const char *path, char (&buf)[B], orchard_json_error *err = nullptr) noexcept
	{
		return orchard_load_json_file(&tree_, path, buf, B, err);
	}

	/** @brief orchard_tick(). */
	orchard_status tick() noexcept { return orchard_tick(&tree_); }
	/** @brief orchard_halt(). */
	void halt() noexcept { orchard_halt(&tree_); }
	/** @brief orchard_clear(). */
	void clear() noexcept { orchard_clear(&tree_); }
	/** @brief Nodes in use by the current tree. */
	std::size_t node_count() const noexcept { return orchard_node_count(&tree_); }
	/** @brief Size of the pool. */
	static constexpr std::size_t capacity() noexcept { return N; }

	/** @brief The C tree, for the C API. */
	orchard_tree *get() noexcept { return &tree_; }
	/** @brief The C tree, for the C API. */
	const orchard_tree *get() const noexcept { return &tree_; }

private:
	orchard_node pool_[N];
	orchard_tree tree_;
};

/* Member functions as leaves */

namespace detail {

template <class = void> struct Hooks {
	static void (*on_exception)(const char *what);
};
template <class X> void (*Hooks<X>::on_exception)(const char *) = nullptr;

} // namespace detail

/**
 * @brief Called with `what()` when member_leaf() catches an exception.
 *
 * nullptr (the default) ignores it. The leaf fails either way.
 */
inline void set_exception_handler(void (*handler)(const char *what)) noexcept
{
	detail::Hooks<>::on_exception = handler;
}

/**
 * @brief A leaf that calls `(user->*Fn)(arg, state)`, with `user` a `T *`.
 *
 * Exceptions must not travel through orchard's C code: when exceptions are
 * enabled, any exception stops here, goes to the handler set with
 * set_exception_handler(), and the leaf returns ORCHARD_FAILURE.
 */
template <class T, orchard_status (T::*Fn)(int32_t, uint32_t *)>
orchard_status member_leaf(void *user, int32_t arg, uint32_t *state) noexcept
{
#ifdef ORCHARD_HPP_EXCEPTIONS
	void (*const handler)(const char *) = detail::Hooks<>::on_exception;

	/* The handler runs inside the catch: what() dies with the exception */
	try {
		return (static_cast<T *>(user)->*Fn)(arg, state);
	} catch (const std::exception &e) {
		if (handler != nullptr) {
			handler(e.what());
		}
	} catch (...) {
		if (handler != nullptr) {
			handler("unknown exception");
		}
	}
	return ORCHARD_FAILURE;
#else
	return (static_cast<T *>(user)->*Fn)(arg, state);
#endif
}

#if defined(__cpp_nontype_template_parameter_auto) && __cpp_nontype_template_parameter_auto >= 201606L

namespace detail {
template <class M> struct member_class;
template <class T> struct member_class<orchard_status (T::*)(int32_t, uint32_t *)> {
	using type = T;
};
} // namespace detail

/** @brief C++17 shorthand: `leaf<&Board::led_on>` for `member_leaf<Board, &Board::led_on>`. */
template <auto Fn>
orchard_status leaf(void *user, int32_t arg, uint32_t *state) noexcept
{
	return member_leaf<typename detail::member_class<decltype(Fn)>::type, Fn>(user, arg, state);
}

#endif

} // namespace orchard

#endif /* ORCHARD_ORCHARD_HPP_ */
