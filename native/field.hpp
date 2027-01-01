#pragma once
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>

// The editor sends a read-only request. Its bytes and the active settings
// must remain identical until the native result is delivered.
namespace omwse_field {
struct Request {
    uint64_t serial=0;
    std::string actor, query;
};
inline bool decode(std::string_view hex, size_t limit, std::string& dest) {
    if (hex.empty() || hex.size()>2*limit || hex.size()%2) return false;
    for (size_t i=0;i<hex.size();i+=2) {
        const auto start=hex.data()+i;
        unsigned value=0;
        auto r=std::from_chars(start,start+2,value,16);
        if (r.ec!=std::errc{} || r.ptr!=start+2 || value<32 || value==127) return false;
        dest.push_back(static_cast<char>(value));
    }
    return true; // UTF-8 is validated again by the Rust ABI.
}
inline Request parse(std::string_view wire, std::string_view settings) {
    constexpr std::string_view prefix="OMWSE_Field_v1_";
    if (!wire.starts_with(prefix) || wire.size()>35200 || settings.size()<6 || settings[0]!='1') return {};
    wire.remove_prefix(prefix.size());
    auto next=[&wire]()->std::string_view{
        auto sep=wire.find('_');
        if (sep==wire.npos) return {};
        auto field=wire.substr(0,sep);
        wire.remove_prefix(sep+1);
        return field;
    };
    Request request;
    auto id=next();
    if (id.empty() || id.size()>10 || id[0]=='0') return {};
    auto result=std::from_chars(id.data(),id.data()+id.size(),request.serial);
    if (result.ec!=std::errc{} || result.ptr!=id.data()+id.size() || request.serial>2147483647
        || !decode(next(),512,request.actor) || !decode(next(),1024,request.query)
        || wire!=settings) return {};
    return request;
}
inline std::string service(uint64_t ticket, const std::string& message) {
    if (!ticket) return {};
    auto prefix=std::to_string(ticket)+" offer ";
    for (const char* kind:{"barter","travel"})
        if (message==prefix+kind) return kind;
    return {};
}
inline bool permitted(const std::string& marker, uint64_t ticket, const std::string& scene, const std::string& kind) {
    return ticket && !scene.empty() && (kind=="barter" || kind=="travel")
        && marker=="OMWSE_Permit_v1_"+std::to_string(ticket)+"_"+scene+"_"+kind;
}
}
