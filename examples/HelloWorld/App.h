#pragma once

// What App.cpp asks of an app.

extern const char* gpAppName;   // window title, and the name of its folder in the user's application data

void CreateWindows();           // called once everything is running: make the app's windows and ChildAdd them to gpMainWin
