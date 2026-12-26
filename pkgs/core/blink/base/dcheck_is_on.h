#ifndef BASE_DCHECK_IS_ON_H_
#define BASE_DCHECK_IS_ON_H_
#if defined(DCHECK_ALWAYS_ON) || !defined(NDEBUG)
#define DCHECK_IS_ON() 1
#else
#define DCHECK_IS_ON() 0
#endif
#endif
