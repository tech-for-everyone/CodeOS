#ifndef BASE_CHECK_OP_H_
#define BASE_CHECK_OP_H_
/* CodeOS Blink-port shim: no base logging in freestanding build. */
#define DCHECK(x) ((void)0)
#define DCHECK_EQ(a,b) ((void)0)
#define DCHECK_NE(a,b) ((void)0)
#define DCHECK_LT(a,b) ((void)0)
#define DCHECK_LE(a,b) ((void)0)
#define DCHECK_GT(a,b) ((void)0)
#define DCHECK_GE(a,b) ((void)0)
#define CHECK(x) ((void)0)
#endif
