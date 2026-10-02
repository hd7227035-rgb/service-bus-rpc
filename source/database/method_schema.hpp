#pragma once
#include <jsoncpp/json/json.h>
#include <set>
#include <string>
namespace myrpc::database {
inline bool validSchema(const Json::Value& schema) {
    if (!schema.isArray() || schema.size() > 32) return false;
    std::set<std::string> names;
    for (const auto& field : schema) {
        if (!field.isObject() || !field.isMember("name") || !field["name"].isString() ||
            !field.isMember("type") || !field["type"].isString()) return false;
        const auto name = field["name"].asString();
        if (name.empty() || name.size() > 128 || !names.insert(name).second) return false;
        if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string::npos)
            return false;
        const auto type = field["type"].asString();
        if (type != "bool" && type != "integer" && type != "number" && type != "string" &&
            type != "array" && type != "object") return false;
    }
    return true;
}
} // namespace myrpc::database
