#pragma once
#include "Common.h"

// Small technical log (app.log in the product's data folder, at most ~512 KB plus one old copy).
// Never write file names, titles or anything about the user's media: only what failed and its code.
void Log(const char* area, const std::string& what, long code = 0);
