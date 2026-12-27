#pragma once

#include "ZTypes.h"
#include <string>
#include <vector>
#include <ZMemBuffer.h>
#include "zhelpers/StringHelpers.h"

std::string FPointToString(const ZFPoint& pointValue);

ZRect       StringToRect(const std::string& sVal);
std::string RectToString(const ZRect& rectValue);

void        StringToInt64Array(const std::string& sVal, std::vector<int64_t>& intArray);
std::string Int64ArrayToString(std::vector<int64_t>& intArray);

std::string FloatArrayToString(std::vector<float>& floatArray);


void        Sprintf(std::string& sOut, const char* format, ...);
void        Sprintf(std::string& sOut, const char* format, va_list args);
