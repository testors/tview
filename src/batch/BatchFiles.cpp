#include "BatchFiles.h"
#include "core/Bytes.h"
#include "core/Errors.h"
#include "core/FileOps.h"

#include <wx/filefn.h>
#include <wx/filename.h>

namespace BatchFiles {

std::vector<uint8_t> read(const wxString &path) { return Bytes::map(path).vector(); }

void write(const wxString &path, const std::vector<uint8_t> &bytes, bool replace) {
    if (replace && wxFileName::FileExists(path) && !wxRemoveFile(path))
        throw TViewError(K("파일을 저장할 수 없습니다."));
    try {
        FileOps::exclusiveWrite(path, bytes.data(), bytes.size());
    } catch (const FileExistsError &) {
        throw TViewError(K("같은 이름의 파일이 이미 있습니다."));
    }
}

} // namespace BatchFiles
