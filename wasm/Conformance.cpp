// The spec's conformance cases on wasm: the code Conformance_test.cpp runs natively, a case in and its error out.
#include "tests/ConformanceCases.h"
#include <emscripten.h>

namespace { std::string result; }
extern "C" EMSCRIPTEN_KEEPALIVE int oo_length() { return (int)result.size(); }
extern "C" EMSCRIPTEN_KEEPALIVE const char* oo_case(const char* text)
{
    result = ooidget_conformance::runCase(nlohmann::json::parse(text));
    return result.c_str();
}
