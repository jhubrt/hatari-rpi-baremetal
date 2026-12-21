/*
 * assert.h pour Hatari et le faux SDL : même comportement que celui de Circle
 * (assertion_failed : message dans le journal, puis arrêt), sans inclure
 * circle/macros.h, dont likely/unlikely entrent en conflit avec ceux de Hatari.
 * Il passe avant include/assert.h de Circle (-I compat en tête).
 */
#ifndef _assert_h
#define _assert_h

#ifdef __cplusplus
extern "C" {
#endif

#ifdef NDEBUG
	#define assert(expr)	((void) 0)
#else
	void assertion_failed (const char *pExpr, const char *pFile, unsigned nLine)
		__attribute__ ((noreturn));

	#define assert(expr)	(  __builtin_expect (!!(expr), 1)	\
				 ? ((void) 0)				\
				 : assertion_failed (#expr, __FILE__, __LINE__))
#endif

#ifndef __cplusplus
	#define ASSERT_STATIC(expr)	extern int assert_static[(expr) ? 1 : -1]
#else
	#define ASSERT_STATIC(expr)	static_assert (expr, #expr)
#endif

#ifdef __cplusplus
}
#endif

#endif
