#include "VectorPath.h"
#include <fstream>
#include <iostream>

int main(int argc, char** argv)
{
    using nlohmann::json;
    try {
        if (argc < 2 || argc > 3) throw std::runtime_error("model.json [sample-intervals]");
        const int intervals = argc == 3 ? std::stoi(argv[2]) : 256;
        if (intervals < 1 || intervals > 8192) throw std::runtime_error("Invalid sample count");
        std::ifstream input(argv[1]);
        if (!input) throw std::runtime_error("Cannot read path model");
        auto model = json::parse(input);
        if (model.contains("widget")) model = model.at("widget").at("state");
        std::string error;
        const auto path = ooidget::vector_path::PreparedPath::prepare(model, &error);
        if (!path) throw std::runtime_error(error);
        json samples = json::array();
        for (int i = 0; i <= intervals; ++i) {
            const double phase = double(i) / intervals;
            const auto value = path->evaluate(phase);
            if (!value) throw std::runtime_error("Invalid native path sample");
            samples.push_back({ { "phase", phase }, { "x", value->position.x }, { "y", value->position.y }, { "dx", value->derivative.x }, { "dy", value->derivative.y } });
        }
        std::cout << json{ { "segments", path->segmentCount() }, { "closed", path->closed() }, { "samples", samples } }.dump() << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
