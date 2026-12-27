#pragma once

#include "ZDebug.h"
#include <exception>

// Runs work and logs any exception it throws; false when there was one. An exception that leaves a thread
// ends the app, so the body of every thread goes through this. Whoever started the thread has to tell what
// waits for it.
template <typename F>
bool ZGuarded(const char* pDoing, F&& work)
{
    try
    {
        work();
        return true;
    }
    catch (const std::exception& e)
    {
        ZERROR("Couldn't ", pDoing, ": ", e.what(), "\n");
    }
    catch (...)
    {
        ZERROR("Couldn't ", pDoing, ": unknown error\n");
    }
    return false;
}
