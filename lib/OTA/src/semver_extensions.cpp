
#include <Arduino.h>

#include <cstring>
#include <sstream>
#include <vector>

#include "semver.h"

using namespace std;

vector<string> split(const string &s, char delim) {
    vector<string> result;
    stringstream ss(s);
    string item;

    while (getline(ss, item, delim)) {
        result.push_back(item);
    }

    return result;
}

semver_t from_string(const string &version) {
    if (version.empty()) {
        return {0, 0, 0, nullptr, nullptr};
    }
    // The prerelease is everything after the first '-', dots included: splitting the whole string on '.' cut
    // "1.10.0-gaggiuino.7" down to "gaggiuino", so every gaggiuino.N compared equal and no update was offered.
    const auto dash = version.find('-');
    auto numbers = split(version.substr(0, dash), '.');
    auto field = [&numbers](size_t i) { return i < numbers.size() ? atoi(numbers[i].c_str()) : 0; };
    char *prerelease_ptr = nullptr;
    if (dash != string::npos && dash + 1 < version.size()) {
        prerelease_ptr = strdup(version.substr(dash + 1).c_str()); // freed by semver_free
    }

    semver_t _ver = {field(0), field(1), field(2), nullptr, prerelease_ptr};

    return _ver;
}

String render_to_string(const semver_t &version) {
    String rendered = String(version.major) + "." + String(version.minor) + "." + String(version.patch);
    if (version.prerelease != nullptr) {
        rendered += "-" + String(version.prerelease);
    }
    return rendered;
}

bool operator>(const semver_t &x, const semver_t &y) { return semver_compare(x, y) > 0; }
