// macOS offers the command as a Finder service declared in Info.plist (Platform::setBatchServiceHandler).
#include "ShellIntegration.h"
#include "core/Errors.h"

namespace ShellIntegration {

bool supported() { return false; }
bool isInstalled() { return false; }
void install() { throw TViewError(K("macOS에서는 Finder 서비스로 일괄 처리를 사용하세요.")); }
void uninstall() {}

wxString description() { return K("Finder 서비스 메뉴의 ‘TView로 일괄 처리’"); }

} // namespace ShellIntegration
