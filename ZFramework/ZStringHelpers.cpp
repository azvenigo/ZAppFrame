#include "ZStringHelpers.h"
#include "ZDebug.h"
#include <string>
#include <locale>
#include <stdio.h>

using namespace std;

#ifdef _DEBUG
#define new new(_NORMAL_BLOCK, THIS_FILE, __LINE__)
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif


string FPointToString(const ZFPoint& pointValue)
{
    std::vector<float> floatArray;
    floatArray.resize(2);
    floatArray[0] = (float)pointValue.x;
    floatArray[1] = (float)pointValue.y;

    return FloatArrayToString(floatArray);
}

ZRect StringToRect(const string& sVal)
{
    std::vector<int64_t> intArray;
    StringToInt64Array(sVal, intArray);
    ZASSERT_MESSAGE(intArray.size() == 4, string("Can't extract exactly 4 values from:\"" + sVal + "\"").c_str());

    return ZRect(intArray[0], intArray[1], intArray[2], intArray[3]);
}

string RectToString(const ZRect& rectValue)
{
    std::vector<int64_t> intArray;
    intArray.push_back(rectValue.left);
    intArray.push_back(rectValue.top);
    intArray.push_back(rectValue.right);
    intArray.push_back(rectValue.bottom);

    return Int64ArrayToString(intArray);
}


void StringToInt64Array(const string& sVal, std::vector<int64_t>& intArray)
{
    // Each number ends at whatever byte follows it, so the separator needn't be named here.
    const char* pVal = sVal.c_str();
    const char* pEnd = pVal + sVal.length();
    while (pVal < pEnd)
    {
        char* pNext = nullptr;
        int64_t nVal = strtoll(pVal, &pNext, 10);
        if (pNext == pVal)
            break;

        intArray.push_back(nVal);
        pVal = pNext + 1;
    }
}


string Int64ArrayToString(std::vector<int64_t>& intArray)
{
    string sValue;
    char buf[32];

    for (uint32_t i = 0; i < intArray.size(); i++)
    {
        snprintf(buf, sizeof(buf), "%lld%c", (long long)intArray[i], SH::kCharSplitTokenA);

        sValue.append(buf);
    }

    if (!sValue.empty())
        sValue = sValue.substr(0, sValue.length()-1 );  // remove the trailing kCharSplitToken

    return sValue;
}

std::string FloatArrayToString(std::vector<float>& floatArray)
{
    string sValue;
    char buf[32];

    for (uint32_t i = 0; i < floatArray.size(); i++)
    {
        snprintf(buf, sizeof(buf), "%f%c", floatArray[i], SH::kCharSplitTokenA);

        sValue.append(buf);
    }

    if (!sValue.empty())
        sValue = sValue.substr(0, sValue.length() - 1); // remove the trailing kCharSplitToken

    return sValue;
}


void Sprintf(string& sOut, const char* lpszFormat, ...)
{
    // Measuring consumes a va_list, so the write needs its own copy.
    va_list args, argsWrite;
    va_start(args, lpszFormat);
    va_copy(argsWrite, args);

    const int len = vsnprintf(nullptr, 0, lpszFormat, args);
    if (len > 0)
    {
        sOut.resize((size_t)len);
        vsnprintf(sOut.data(), (size_t)len + 1, lpszFormat, argsWrite);     // +1: the string's own terminator
    }
    else
        sOut.clear();

    va_end(argsWrite);
    va_end(args);
}
