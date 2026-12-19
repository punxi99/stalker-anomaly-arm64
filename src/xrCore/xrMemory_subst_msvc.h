#ifdef DEBUG_MEMORY_NAME
// new(0)
template <class T>
IC T* xr_new()
{
    T* ptr = (T*)Memory.mem_alloc(sizeof(T), typeid(T).name());
    return new (ptr)T();
}
// new(1)
template <class T, class P1>
IC T* xr_new(const P1& p1)
{
    T* ptr = (T*)Memory.mem_alloc(sizeof(T), typeid(T).name());
    return new (ptr)T(p1);
}
// new(2)
template <class T, class P1, class P2>
IC T* xr_new(const P1& p1, const P2& p2)
{
    T* ptr = (T*)Memory.mem_alloc(sizeof(T), typeid(T).name());
    return new (ptr)T(p1, p2);
}
// new(3)
template <class T, class P1, class P2, class P3>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3)
{
    T* ptr = (T*)Memory.mem_alloc(sizeof(T), typeid(T).name());
    return new (ptr)T(p1, p2, p3);
}
// new(4)
template <class T, class P1, class P2, class P3, class P4>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3, const P4& p4)
{
    T* ptr = (T*)Memory.mem_alloc(sizeof(T), typeid(T).name());
    return new (ptr)T(p1, p2, p3, p4);
}
// new(5)
template <class T, class P1, class P2, class P3, class P4, class P5>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3, const P4& p4, const P5& p5)
{
    T* ptr = (T*)Memory.mem_alloc(sizeof(T), typeid(T).name());
    return new (ptr)T(p1, p2, p3, p4, p5);
}
// new(6)
template <class T, class P1, class P2, class P3, class P4, class P5, class P6>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3, const P4& p4, const P5& p5, const P6& p6)
{
    T* ptr = (T*)Memory.mem_alloc(sizeof(T), typeid(T).name());
    return new (ptr)T(p1, p2, p3, p4, p5, p6);
}
// new(7)
template <class T, class P1, class P2, class P3, class P4, class P5, class P6, class P7>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3, const P4& p4, const P5& p5, const P6& p6, const P7& p7)
{
    T* ptr = (T*)Memory.mem_alloc(sizeof(T), typeid(T).name());
    return new (ptr)T(p1, p2, p3, p4, p5, p6, p7);
}
// new(8)
template <class T, class P1, class P2, class P3, class P4, class P5, class P6, class P7, class P8>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3, const P4& p4, const P5& p5, const P6& p6, const P7& p7, const P8& p8)
{
    T* ptr = (T*)Memory.mem_alloc(sizeof(T), typeid(T).name());
    return new (ptr)T(p1, p2, p3, p4, p5, p6, p7, p8);
}
// new(9)
template <class T, class P1, class P2, class P3, class P4, class P5, class P6, class P7, class P8, class P9>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3, const P4& p4, const P5& p5, const P6& p6, const P7& p7, const P8& p8, const P8& p9)
{
    T* ptr = (T*)Memory.mem_alloc(sizeof(T), typeid(T).name());
    return new (ptr)T(p1, p2, p3, p4, p5, p6, p7, p8, p9);
}
#else // DEBUG_MEMORY_NAME
// new(0)
template <class T>
IC T* xr_new()
{
	T* ptr = (T*)Memory.mem_alloc(sizeof(T));
	return new(ptr)T();
}

// new(1)
template <class T, class P1>
IC T* xr_new(const P1& p1)
{
	T* ptr = (T*)Memory.mem_alloc(sizeof(T));
	return new(ptr)T(p1);
}

// new(2)
template <class T, class P1, class P2>
IC T* xr_new(const P1& p1, const P2& p2)
{
	T* ptr = (T*)Memory.mem_alloc(sizeof(T));
	return new(ptr)T(p1, p2);
}

// new(3)
template <class T, class P1, class P2, class P3>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3)
{
	T* ptr = (T*)Memory.mem_alloc(sizeof(T));
	return new(ptr)T(p1, p2, p3);
}

// new(4)
template <class T, class P1, class P2, class P3, class P4>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3, const P4& p4)
{
	T* ptr = (T*)Memory.mem_alloc(sizeof(T));
	return new(ptr)T(p1, p2, p3, p4);
}

// new(5)
template <class T, class P1, class P2, class P3, class P4, class P5>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3, const P4& p4, const P5& p5)
{
	T* ptr = (T*)Memory.mem_alloc(sizeof(T));
	return new(ptr)T(p1, p2, p3, p4, p5);
}

// new(6)
template <class T, class P1, class P2, class P3, class P4, class P5, class P6>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3, const P4& p4, const P5& p5, const P6& p6)
{
	T* ptr = (T*)Memory.mem_alloc(sizeof(T));
	return new(ptr)T(p1, p2, p3, p4, p5, p6);
}

// new(7)
template <class T, class P1, class P2, class P3, class P4, class P5, class P6, class P7>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3, const P4& p4, const P5& p5, const P6& p6, const P7& p7)
{
	T* ptr = (T*)Memory.mem_alloc(sizeof(T));
	return new(ptr)T(p1, p2, p3, p4, p5, p6, p7);
}

// new(8)
template <class T, class P1, class P2, class P3, class P4, class P5, class P6, class P7, class P8>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3, const P4& p4, const P5& p5, const P6& p6, const P7& p7,
             const P8& p8)
{
	T* ptr = (T*)Memory.mem_alloc(sizeof(T));
	return new(ptr)T(p1, p2, p3, p4, p5, p6, p7, p8);
}

// new(9)
template <class T, class P1, class P2, class P3, class P4, class P5, class P6, class P7, class P8, class P9>
IC T* xr_new(const P1& p1, const P2& p2, const P3& p3, const P4& p4, const P5& p5, const P6& p6, const P7& p7,
             const P8& p8, const P8& p9)
{
	T* ptr = (T*)Memory.mem_alloc(sizeof(T));
	return new(ptr)T(p1, p2, p3, p4, p5, p6, p7, p8, p9);
}
#endif // DEBUG_MEMORY_NAME

#include <fast_dynamic_cast/fast_dynamic_cast.hpp>
#if defined(XR_PLATFORM_APPLE)
#include <type_traits>
#include <memory>
#endif

// demonized smart_cast (M3-E deferred): xr_shared_ptr/xr_unique_ptr aliases used by the
// is_smart_ptr trait in xrServerEntities/smart_cast.h (engine-b73 xrMemory_subst_msvc.h L119-L125).
// No apple call sites yet; the aliases only make smart_cast over these smart pointers
// behave exactly as in b73.
template <bool _is_pm, typename T>
struct xr_special_free;

template <typename T>
using xr_shared_ptr = std::shared_ptr<T>;

template <typename T>
using xr_unique_ptr = std::unique_ptr<T, xr_special_free<false, T>>;

template <bool _is_pm, typename T>
struct xr_special_free
{
	IC void operator()(T*& ptr)
	{
#if defined(XR_PLATFORM_APPLE)
		// The destructor of an abstract class is the complete-object one, which clang compiles to a trap when the class has
		// no virtual destructor (MSVC ran the base destructor). Give the class a virtual destructor.
		static_assert(!std::is_abstract<T>::value || std::has_virtual_destructor<T>::value,
			"xr_delete of an abstract class without a virtual destructor traps at run time");
#endif
		void* _real_ptr = fast_dynamic_cast<void*>(ptr);
		ptr->~T();
		Memory.mem_free(_real_ptr);
	}
};

template <typename T>
struct xr_special_free<false, T>
{
	IC void operator()(T*& ptr)
	{
		ptr->~T();
		Memory.mem_free(ptr);
	}
};

template <class T>
IC void xr_delete(T*& ptr)
{
	if (ptr)
	{
		xr_special_free<is_polymorphic<T>::result, T>()(ptr);
		ptr = NULL;
	}
}

template <class T>
IC void xr_delete(T* const& ptr)
{
	if (ptr)
	{
		xr_special_free<is_polymorphic<T>::result, T>()(const_cast<T*&>(ptr));
		const_cast<T*&>(ptr) = NULL;
	}
}

#ifdef DEBUG_MEMORY_MANAGER
void XRCORE_API mem_alloc_gather_stats(const bool& value);
void XRCORE_API mem_alloc_gather_stats_frequency(const float& value);
void XRCORE_API mem_alloc_show_stats();
void XRCORE_API mem_alloc_clear_stats();
#endif // DEBUG_MEMORY_MANAGER
