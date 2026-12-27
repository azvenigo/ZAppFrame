#pragma once

#include <set>
#include <algorithm>
#include <string>
#include <assert.h>


static std::set<std::string> gZAssertExclusionSet;      // assertions the user has chosen to ignore
static char gZAssertBuf[256];                           // for building an assert's identifier

#ifdef _DEBUG

// ZASSERT(assertion): shows a generic assertion failed dialog.
#define ZASSERT(x) {\
    if (!(x)) {\
    printf(gZAssertBuf, "%s%d", __FILE__, __LINE__);\
    std::string sFileAndLine(gZAssertBuf);\
    if (find(gZAssertExclusionSet.begin(), gZAssertExclusionSet.end(), sFileAndLine) == gZAssertExclusionSet.end()) \
{\
    assert(x);\
}\
    }\
}

#define ZRELEASE_ASSERT(x) ZASSERT(x)

// ZASSERT_MESSAGE(assertion, message): shows a custom message if the assertion fails.
#define ZASSERT_MESSAGE(x, msg) {\
    assert(x);\
}
#else
#define ZASSERT(x)
#define ZRELEASE_ASSERT(x) { if (!(x)) { __debugbreak(); } }
#define ZASSERT_MESSAGE(x, msg)
#endif

