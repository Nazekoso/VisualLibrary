#pragma once
#include "../DesignSystem/Widgets.h"
#include "../../VisualLibrary/Installer/Core.h"

// Updates of the running application, the same in the four of them. Each one only looks for its own.
// Looks for a new version, tells the person, downloads it in the background and, when the window closes, hands over to
// Update.exe (or, in Visual Library, to the new program itself), which replaces the files and opens it again.
namespace Updates {
void Start();                       // from AppBase::Init
void Form(::Form& f);               // its card in Settings
std::wstring Source();              // where versions come from: GitHub, or the one chosen in Settings
bool Beta();                        // also trial versions
std::wstring ErrorText(const vl::Result& r, const std::wstring& app);
}
