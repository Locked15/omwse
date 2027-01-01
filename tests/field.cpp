#include "../native/field.hpp"
#include <cassert>

int main() {
    using namespace omwse_field;
    const std::string settings="111_6162";
    const std::string prefix="OMWSE_Field_v1_";
    auto request=parse(prefix+"21_4e_d18f_"+settings,settings);
    assert(request.serial==21 && request.actor=="N" && request.query=="\xd1\x8f");
    for (const char* frame:{"0_4e_51","01_4e_51","2147483648_4e_51","1_4e_","1__51",
                            "1_4e_0a","1_00_51","1_4e_7f","1_4e_5","1_4e_x1","1_4e_51_12"})
        assert(!parse(prefix+frame+"_"+settings,settings).serial);
    assert(!parse(prefix+"1_4e_51_111_61",settings).serial);
    assert(!parse(prefix+"1_4e_51_011_61","011_61").serial);
    assert(!parse(prefix+"1_4e_"+std::string(2050,'6')+"_"+settings,settings).serial);
    assert(service(42,"42 offer travel")=="travel");
    assert(service(42,"42 offer barter")=="barter");
    for (const char* message:{"41 offer barter","42 offer travel now","42 offer training","42 barter"})
        assert(service(42,message).empty());
    const std::string consent="OMWSE_Permit_v1_42_22_travel";
    assert(permitted(consent,42,"22","travel"));
    assert(!permitted("",42,"22","travel"));
    assert(!permitted(consent,43,"22","travel"));
    assert(!permitted(consent,42,"23","travel"));
    assert(!permitted(consent,42,"22","barter"));
}
