#include "file_icons.h"

const uint32_t file_icon_colors[] = {
    0x404040, // a: edges
    0xF0C050, // b: folder
    0xFFE090, // c: light part of a folder
    0xC09030, // d: dark part of it
    0xFFFFFF, // e: paper
    0xD8D8D8, // f: shadow on paper
    0x7080A0, // g: written lines
    0x6CA6CD, // h: sky
    0x5B8C5A, // i: grass
    0xFFD040, // j: sun
    0xA0A4A8, // k: metal
    0x606870, // l: dark metal
    0x40D060, // m: light of a drive
    0x8A3B12, // n: title of a window
    0x202428, // o: inside of a window
    0x50E0E0, // p: text in it
};

const char* const file_icons[][16] = {
    [KIND_DRIVE] = {
        "                ",
        "                ",
        "                ",
        "   aaaaaaaaaa   ",
        "  aeeeeeeeeeea  ",
        "  aekkkkkkkkfa  ",
        " aekkkkkkkkkkfa ",
        " aekkkkkkkkkkfa ",
        "aaaaaaaaaaaaaaaa",
        "aeeeeeeeeeeeeeea",
        "aekkkkkkkkkkkkla",
        "aekllllllkkkmkla",
        "aekkkkkkkkkkkkla",
        "alllllllllllllla",
        " aaaaaaaaaaaaaa ",
        "                ",
    },
    [KIND_FOLDER] = {
        "                ",
        "                ",
        " aaaaaa         ",
        "abbbbbba        ",
        "abbbbbbbaaaaaaa ",
        "abbbbbbbbbbbbbba",
        "accccccccccccccd",
        "abbbbbbbbbbbbbda",
        "abbbbbbbbbbbbbda",
        "abbbbbbbbbbbbbda",
        "abbbbbbbbbbbbbda",
        "abbbbbbbbbbbbbda",
        "addddddddddddda ",
        " aaaaaaaaaaaaaa ",
        "                ",
        "                ",
    },
    [KIND_PICTURE] = {
        "                ",
        "aaaaaaaaaaaaaaaa",
        "aeeeeeeeeeeeeeea",
        "aehhhhhhhhhhhhea",
        "aehhhhhhhhjjhhea",
        "aehhhhhhhjjjjhea",
        "aehhhhhhhjjjjhea",
        "aehhhihhhhjjhhea",
        "aehhiiihhhhhhhea",
        "aehiiiiihhhihhea",
        "aeiiiiiiihiiihea",
        "aeiiiiiiiiiiiiea",
        "aeiiiiiiiiiiiiea",
        "aeeeeeeeeeeeeeea",
        "aaaaaaaaaaaaaaaa",
        "                ",
    },
    [KIND_TEXT] = {
        "  aaaaaaaaa     ",
        "  aeeeeeeefa    ",
        "  aeeeeeeefea   ",
        "  aegggggeffaa  ",
        "  aeeeeeeeeefa  ",
        "  aegggggggefa  ",
        "  aeeeeeeeeefa  ",
        "  aegggggggefa  ",
        "  aeeeeeeeeefa  ",
        "  aegggggggefa  ",
        "  aeeeeeeeeefa  ",
        "  aeggggeeeefa  ",
        "  aeeeeeeeeefa  ",
        "  afffffffffa   ",
        "  aaaaaaaaaaa   ",
        "                ",
    },
    [KIND_PROGRAM] = {
        "                ",
        "aaaaaaaaaaaaaaaa",
        "annnnnnnnnnnnnea",
        "annnnnnnnnnnnnna",
        "aaaaaaaaaaaaaaaa",
        "aoooooooooooooa ",
        "aopoooooooooooa ",
        "aoopooooooooooa ",
        "aooopoooooooooa ",
        "aoopooooooooooa ",
        "aopooppppoooooa ",
        "aoooooooooooooa ",
        "aoooooooooooooa ",
        "aaaaaaaaaaaaaaaa",
        "                ",
        "                ",
    },
    [KIND_OTHER] = {
        "  aaaaaaaaa     ",
        "  aeeeeeeefa    ",
        "  aeeeeeeefea   ",
        "  aeeeeeeeffaa  ",
        "  aeeeeeeeeefa  ",
        "  aeeeeeeeeefa  ",
        "  aeeeeeeeeefa  ",
        "  aeeeeeeeeefa  ",
        "  aeeeeeeeeefa  ",
        "  aeeeeeeeeefa  ",
        "  aeeeeeeeeefa  ",
        "  aeeeeeeeeefa  ",
        "  aeeeeeeeeefa  ",
        "  afffffffffa   ",
        "  aaaaaaaaaaa   ",
        "                ",
    },
    [KIND_SOUND] = {
        "                ",
        "     aaaaaaaaaa ",
        "     aooooooooa ",
        "     aooooooooa ",
        "     aaaaaaaaaa ",
        "     aa      aa ",
        "     aa      aa ",
        "     aa      aa ",
        "     aa      aa ",
        "     aa      aa ",
        "  aaaaa   aaaaa ",
        " aooooa  aooooa ",
        " aooooa  aooooa ",
        " aooooa  aooooa ",
        "  aaaa    aaaa  ",
        "                ",
    },
};
