#pragma once
// Included after UltraFaceData. The high offset bit selects the extra ROM bank.
namespace UltraType {
using namespace UltraFaceTypes;
extern const Font menuSets[4][17];
extern const Digits extraDigits[2][2];
extern const uint8_t bytes[];
inline uint8_t menuId=0, digitId=0;
inline constexpr const char *names[]={"Inter","Barlow","Noto Serif","JetBrains Mono"};
inline const uint8_t *runs(const G &g){
    return g.off & 0x80000000u ? bytes+(g.off & 0x7fffffffu) : UltraFaceData::rle+g.off;
}
inline const Font &font(int i){return menuSets[menuId<4?menuId:0][i];}
inline void restore(uint8_t menu,uint8_t digits){
    menuId=menu<4?menu:0;
    digitId=digits<=4?digits:0;
}
inline const Digits &digits(int styleSet,bool wide){
    const unsigned pick=digitId;
    if(pick==3 || pick==4)return extraDigits[pick-3][wide];
    return UltraFaceData::digits[pick==1?0:pick==2?1:styleSet][wide];
}
}
