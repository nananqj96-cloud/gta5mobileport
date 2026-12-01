#include "../src/dev_library.h"
#include <cassert>
#include <filesystem>
#include <string>
int main() {
    using namespace vicebox;
    auto path = std::filesystem::temp_directory_path() / "aetherix-dev-library-test.txt";
    std::vector<DevGame> in = {{"Web \\\"Demo", 0, "https://example.com/?q=1", true},
                               {"HTML", 1, "<p>hi\n\"world\"</p>", false},
                               {"App", 2, "C:\\Games\\x.exe", true}};
    assert(SaveDevLibrary(path, in));
    auto out = LoadDevLibrary(path);
    assert(out.size() == in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        assert(out[i].name == in[i].name && out[i].kind == in[i].kind &&
               out[i].content == in[i].content && out[i].enabled == in[i].enabled);
    }
    assert(FileUrlFromUtf8Path("C:\\My Games\\a #1.html") == "file:///C:/My%20Games/a%20%231.html");
    assert(SaveDevLibrary(path, {}));
    assert(LoadDevLibrary(path).empty());
    std::filesystem::remove(path);
}
