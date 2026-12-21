#include "rc/windows1252.h"

namespace rc {
namespace windows1252 {

uint16_t toCodepoint(uint8_t c) {
    switch (c) {
    case 0x80: return 0x20ac; // Euro Sign
    case 0x82: return 0x201a; // Single Low-9 Quotation Mark
    case 0x83: return 0x0192; // Latin Small Letter F With Hook
    case 0x84: return 0x201e; // Double Low-9 Quotation Mark
    case 0x85: return 0x2026; // Horizontal Ellipsis
    case 0x86: return 0x2020; // Dagger
    case 0x87: return 0x2021; // Double Dagger
    case 0x88: return 0x02c6; // Modifier Letter Circumflex Accent
    case 0x89: return 0x2030; // Per Mille Sign
    case 0x8a: return 0x0160; // Latin Capital Letter S With Caron
    case 0x8b: return 0x2039; // Single Left-Pointing Angle Quotation Mark
    case 0x8c: return 0x0152; // Latin Capital Ligature Oe
    case 0x8e: return 0x017d; // Latin Capital Letter Z With Caron
    case 0x91: return 0x2018; // Left Single Quotation Mark
    case 0x92: return 0x2019; // Right Single Quotation Mark
    case 0x93: return 0x201c; // Left Double Quotation Mark
    case 0x94: return 0x201d; // Right Double Quotation Mark
    case 0x95: return 0x2022; // Bullet
    case 0x96: return 0x2013; // En Dash
    case 0x97: return 0x2014; // Em Dash
    case 0x98: return 0x02dc; // Small Tilde
    case 0x99: return 0x2122; // Trade Mark Sign
    case 0x9a: return 0x0161; // Latin Small Letter S With Caron
    case 0x9b: return 0x203a; // Single Right-Pointing Angle Quotation Mark
    case 0x9c: return 0x0153; // Latin Small Ligature Oe
    case 0x9e: return 0x017e; // Latin Small Letter Z With Caron
    case 0x9f: return 0x0178; // Latin Capital Letter Y With Diaeresis
    default: return c;
    }
}

std::optional<uint8_t> bestFitFromCodepoint(uint32_t codepoint) {
    if (codepoint >= 0x00 && codepoint <= 0x7F ||
        codepoint == 0x81 ||
        codepoint == 0x8D ||
        codepoint == 0x8F ||
        codepoint == 0x90 ||
        codepoint == 0x9D ||
        codepoint >= 0xA0 && codepoint <= 0xFF) return static_cast<uint8_t>(codepoint);
    switch (codepoint) {
    case 0x0100: return 0x41;  // Latin Capital Letter A With Macron
    case 0x0101: return 0x61;  // Latin Small Letter A With Macron
    case 0x0102: return 0x41;  // Latin Capital Letter A With Breve
    case 0x0103: return 0x61;  // Latin Small Letter A With Breve
    case 0x0104: return 0x41;  // Latin Capital Letter A With Ogonek
    case 0x0105: return 0x61;  // Latin Small Letter A With Ogonek
    case 0x0106: return 0x43;  // Latin Capital Letter C With Acute
    case 0x0107: return 0x63;  // Latin Small Letter C With Acute
    case 0x0108: return 0x43;  // Latin Capital Letter C With Circumflex
    case 0x0109: return 0x63;  // Latin Small Letter C With Circumflex
    case 0x010a: return 0x43;  // Latin Capital Letter C With Dot Above
    case 0x010b: return 0x63;  // Latin Small Letter C With Dot Above
    case 0x010c: return 0x43;  // Latin Capital Letter C With Caron
    case 0x010d: return 0x63;  // Latin Small Letter C With Caron
    case 0x010e: return 0x44;  // Latin Capital Letter D With Caron
    case 0x010f: return 0x64;  // Latin Small Letter D With Caron
    case 0x0110: return 0xd0;  // Latin Capital Letter D With Stroke
    case 0x0111: return 0x64;  // Latin Small Letter D With Stroke
    case 0x0112: return 0x45;  // Latin Capital Letter E With Macron
    case 0x0113: return 0x65;  // Latin Small Letter E With Macron
    case 0x0114: return 0x45;  // Latin Capital Letter E With Breve
    case 0x0115: return 0x65;  // Latin Small Letter E With Breve
    case 0x0116: return 0x45;  // Latin Capital Letter E With Dot Above
    case 0x0117: return 0x65;  // Latin Small Letter E With Dot Above
    case 0x0118: return 0x45;  // Latin Capital Letter E With Ogonek
    case 0x0119: return 0x65;  // Latin Small Letter E With Ogonek
    case 0x011a: return 0x45;  // Latin Capital Letter E With Caron
    case 0x011b: return 0x65;  // Latin Small Letter E With Caron
    case 0x011c: return 0x47;  // Latin Capital Letter G With Circumflex
    case 0x011d: return 0x67;  // Latin Small Letter G With Circumflex
    case 0x011e: return 0x47;  // Latin Capital Letter G With Breve
    case 0x011f: return 0x67;  // Latin Small Letter G With Breve
    case 0x0120: return 0x47;  // Latin Capital Letter G With Dot Above
    case 0x0121: return 0x67;  // Latin Small Letter G With Dot Above
    case 0x0122: return 0x47;  // Latin Capital Letter G With Cedilla
    case 0x0123: return 0x67;  // Latin Small Letter G With Cedilla
    case 0x0124: return 0x48;  // Latin Capital Letter H With Circumflex
    case 0x0125: return 0x68;  // Latin Small Letter H With Circumflex
    case 0x0126: return 0x48;  // Latin Capital Letter H With Stroke
    case 0x0127: return 0x68;  // Latin Small Letter H With Stroke
    case 0x0128: return 0x49;  // Latin Capital Letter I With Tilde
    case 0x0129: return 0x69;  // Latin Small Letter I With Tilde
    case 0x012a: return 0x49;  // Latin Capital Letter I With Macron
    case 0x012b: return 0x69;  // Latin Small Letter I With Macron
    case 0x012c: return 0x49;  // Latin Capital Letter I With Breve
    case 0x012d: return 0x69;  // Latin Small Letter I With Breve
    case 0x012e: return 0x49;  // Latin Capital Letter I With Ogonek
    case 0x012f: return 0x69;  // Latin Small Letter I With Ogonek
    case 0x0130: return 0x49;  // Latin Capital Letter I With Dot Above
    case 0x0131: return 0x69;  // Latin Small Letter Dotless I
    case 0x0134: return 0x4a;  // Latin Capital Letter J With Circumflex
    case 0x0135: return 0x6a;  // Latin Small Letter J With Circumflex
    case 0x0136: return 0x4b;  // Latin Capital Letter K With Cedilla
    case 0x0137: return 0x6b;  // Latin Small Letter K With Cedilla
    case 0x0139: return 0x4c;  // Latin Capital Letter L With Acute
    case 0x013a: return 0x6c;  // Latin Small Letter L With Acute
    case 0x013b: return 0x4c;  // Latin Capital Letter L With Cedilla
    case 0x013c: return 0x6c;  // Latin Small Letter L With Cedilla
    case 0x013d: return 0x4c;  // Latin Capital Letter L With Caron
    case 0x013e: return 0x6c;  // Latin Small Letter L With Caron
    case 0x0141: return 0x4c;  // Latin Capital Letter L With Stroke
    case 0x0142: return 0x6c;  // Latin Small Letter L With Stroke
    case 0x0143: return 0x4e;  // Latin Capital Letter N With Acute
    case 0x0144: return 0x6e;  // Latin Small Letter N With Acute
    case 0x0145: return 0x4e;  // Latin Capital Letter N With Cedilla
    case 0x0146: return 0x6e;  // Latin Small Letter N With Cedilla
    case 0x0147: return 0x4e;  // Latin Capital Letter N With Caron
    case 0x0148: return 0x6e;  // Latin Small Letter N With Caron
    case 0x014c: return 0x4f;  // Latin Capital Letter O With Macron
    case 0x014d: return 0x6f;  // Latin Small Letter O With Macron
    case 0x014e: return 0x4f;  // Latin Capital Letter O With Breve
    case 0x014f: return 0x6f;  // Latin Small Letter O With Breve
    case 0x0150: return 0x4f;  // Latin Capital Letter O With Double Acute
    case 0x0151: return 0x6f;  // Latin Small Letter O With Double Acute
    case 0x0152: return 0x8c;  // Latin Capital Ligature Oe
    case 0x0153: return 0x9c;  // Latin Small Ligature Oe
    case 0x0154: return 0x52;  // Latin Capital Letter R With Acute
    case 0x0155: return 0x72;  // Latin Small Letter R With Acute
    case 0x0156: return 0x52;  // Latin Capital Letter R With Cedilla
    case 0x0157: return 0x72;  // Latin Small Letter R With Cedilla
    case 0x0158: return 0x52;  // Latin Capital Letter R With Caron
    case 0x0159: return 0x72;  // Latin Small Letter R With Caron
    case 0x015a: return 0x53;  // Latin Capital Letter S With Acute
    case 0x015b: return 0x73;  // Latin Small Letter S With Acute
    case 0x015c: return 0x53;  // Latin Capital Letter S With Circumflex
    case 0x015d: return 0x73;  // Latin Small Letter S With Circumflex
    case 0x015e: return 0x53;  // Latin Capital Letter S With Cedilla
    case 0x015f: return 0x73;  // Latin Small Letter S With Cedilla
    case 0x0160: return 0x8a;  // Latin Capital Letter S With Caron
    case 0x0161: return 0x9a;  // Latin Small Letter S With Caron
    case 0x0162: return 0x54;  // Latin Capital Letter T With Cedilla
    case 0x0163: return 0x74;  // Latin Small Letter T With Cedilla
    case 0x0164: return 0x54;  // Latin Capital Letter T With Caron
    case 0x0165: return 0x74;  // Latin Small Letter T With Caron
    case 0x0166: return 0x54;  // Latin Capital Letter T With Stroke
    case 0x0167: return 0x74;  // Latin Small Letter T With Stroke
    case 0x0168: return 0x55;  // Latin Capital Letter U With Tilde
    case 0x0169: return 0x75;  // Latin Small Letter U With Tilde
    case 0x016a: return 0x55;  // Latin Capital Letter U With Macron
    case 0x016b: return 0x75;  // Latin Small Letter U With Macron
    case 0x016c: return 0x55;  // Latin Capital Letter U With Breve
    case 0x016d: return 0x75;  // Latin Small Letter U With Breve
    case 0x016e: return 0x55;  // Latin Capital Letter U With Ring Above
    case 0x016f: return 0x75;  // Latin Small Letter U With Ring Above
    case 0x0170: return 0x55;  // Latin Capital Letter U With Double Acute
    case 0x0171: return 0x75;  // Latin Small Letter U With Double Acute
    case 0x0172: return 0x55;  // Latin Capital Letter U With Ogonek
    case 0x0173: return 0x75;  // Latin Small Letter U With Ogonek
    case 0x0174: return 0x57;  // Latin Capital Letter W With Circumflex
    case 0x0175: return 0x77;  // Latin Small Letter W With Circumflex
    case 0x0176: return 0x59;  // Latin Capital Letter Y With Circumflex
    case 0x0177: return 0x79;  // Latin Small Letter Y With Circumflex
    case 0x0178: return 0x9f;  // Latin Capital Letter Y With Diaeresis
    case 0x0179: return 0x5a;  // Latin Capital Letter Z With Acute
    case 0x017a: return 0x7a;  // Latin Small Letter Z With Acute
    case 0x017b: return 0x5a;  // Latin Capital Letter Z With Dot Above
    case 0x017c: return 0x7a;  // Latin Small Letter Z With Dot Above
    case 0x017d: return 0x8e;  // Latin Capital Letter Z With Caron
    case 0x017e: return 0x9e;  // Latin Small Letter Z With Caron
    case 0x0180: return 0x62;  // Latin Small Letter B With Stroke
    case 0x0189: return 0xd0;  // Latin Capital Letter African D
    case 0x0191: return 0x83;  // Latin Capital Letter F With Hook
    case 0x0192: return 0x83;  // Latin Small Letter F With Hook
    case 0x0197: return 0x49;  // Latin Capital Letter I With Stroke
    case 0x019a: return 0x6c;  // Latin Small Letter L With Bar
    case 0x019f: return 0x4f;  // Latin Capital Letter O With Middle Tilde
    case 0x01a0: return 0x4f;  // Latin Capital Letter O With Horn
    case 0x01a1: return 0x6f;  // Latin Small Letter O With Horn
    case 0x01ab: return 0x74;  // Latin Small Letter T With Palatal Hook
    case 0x01ae: return 0x54;  // Latin Capital Letter T With Retroflex Hook
    case 0x01af: return 0x55;  // Latin Capital Letter U With Horn
    case 0x01b0: return 0x75;  // Latin Small Letter U With Horn
    case 0x01b6: return 0x7a;  // Latin Small Letter Z With Stroke
    case 0x01c0: return 0x7c;  // Latin Letter Dental Click
    case 0x01c3: return 0x21;  // Latin Letter Retroflex Click
    case 0x01cd: return 0x41;  // Latin Capital Letter A With Caron
    case 0x01ce: return 0x61;  // Latin Small Letter A With Caron
    case 0x01cf: return 0x49;  // Latin Capital Letter I With Caron
    case 0x01d0: return 0x69;  // Latin Small Letter I With Caron
    case 0x01d1: return 0x4f;  // Latin Capital Letter O With Caron
    case 0x01d2: return 0x6f;  // Latin Small Letter O With Caron
    case 0x01d3: return 0x55;  // Latin Capital Letter U With Caron
    case 0x01d4: return 0x75;  // Latin Small Letter U With Caron
    case 0x01d5: return 0x55;  // Latin Capital Letter U With Diaeresis And Macron
    case 0x01d6: return 0x75;  // Latin Small Letter U With Diaeresis And Macron
    case 0x01d7: return 0x55;  // Latin Capital Letter U With Diaeresis And Acute
    case 0x01d8: return 0x75;  // Latin Small Letter U With Diaeresis And Acute
    case 0x01d9: return 0x55;  // Latin Capital Letter U With Diaeresis And Caron
    case 0x01da: return 0x75;  // Latin Small Letter U With Diaeresis And Caron
    case 0x01db: return 0x55;  // Latin Capital Letter U With Diaeresis And Grave
    case 0x01dc: return 0x75;  // Latin Small Letter U With Diaeresis And Grave
    case 0x01de: return 0x41;  // Latin Capital Letter A With Diaeresis And Macron
    case 0x01df: return 0x61;  // Latin Small Letter A With Diaeresis And Macron
    case 0x01e4: return 0x47;  // Latin Capital Letter G With Stroke
    case 0x01e5: return 0x67;  // Latin Small Letter G With Stroke
    case 0x01e6: return 0x47;  // Latin Capital Letter G With Caron
    case 0x01e7: return 0x67;  // Latin Small Letter G With Caron
    case 0x01e8: return 0x4b;  // Latin Capital Letter K With Caron
    case 0x01e9: return 0x6b;  // Latin Small Letter K With Caron
    case 0x01ea: return 0x4f;  // Latin Capital Letter O With Ogonek
    case 0x01eb: return 0x6f;  // Latin Small Letter O With Ogonek
    case 0x01ec: return 0x4f;  // Latin Capital Letter O With Ogonek And Macron
    case 0x01ed: return 0x6f;  // Latin Small Letter O With Ogonek And Macron
    case 0x01f0: return 0x6a;  // Latin Small Letter J With Caron
    case 0x0261: return 0x67;  // Latin Small Letter Script G
    case 0x02b9: return 0x27;  // Modifier Letter Prime
    case 0x02ba: return 0x22;  // Modifier Letter Double Prime
    case 0x02bc: return 0x27;  // Modifier Letter Apostrophe
    case 0x02c4: return 0x5e;  // Modifier Letter Up Arrowhead
    case 0x02c6: return 0x88;  // Modifier Letter Circumflex Accent
    case 0x02c8: return 0x27;  // Modifier Letter Vertical Line
    case 0x02c9: return 0xaf;  // Modifier Letter Macron
    case 0x02ca: return 0xb4;  // Modifier Letter Acute Accent
    case 0x02cb: return 0x60;  // Modifier Letter Grave Accent
    case 0x02cd: return 0x5f;  // Modifier Letter Low Macron
    case 0x02da: return 0xb0;  // Ring Above
    case 0x02dc: return 0x98;  // Small Tilde
    case 0x0300: return 0x60;  // Combining Grave Accent
    case 0x0301: return 0xb4;  // Combining Acute Accent
    case 0x0302: return 0x5e;  // Combining Circumflex Accent
    case 0x0303: return 0x7e;  // Combining Tilde
    case 0x0304: return 0xaf;  // Combining Macron
    case 0x0305: return 0xaf;  // Combining Overline
    case 0x0308: return 0xa8;  // Combining Diaeresis
    case 0x030a: return 0xb0;  // Combining Ring Above
    case 0x030e: return 0x22;  // Combining Double Vertical Line Above
    case 0x0327: return 0xb8;  // Combining Cedilla
    case 0x0331: return 0x5f;  // Combining Macron Below
    case 0x0332: return 0x5f;  // Combining Low Line
    case 0x037e: return 0x3b;  // Greek Question Mark
    case 0x0393: return 0x47;  // Greek Capital Letter Gamma
    case 0x0398: return 0x54;  // Greek Capital Letter Theta
    case 0x03a3: return 0x53;  // Greek Capital Letter Sigma
    case 0x03a6: return 0x46;  // Greek Capital Letter Phi
    case 0x03a9: return 0x4f;  // Greek Capital Letter Omega
    case 0x03b1: return 0x61;  // Greek Small Letter Alpha
    case 0x03b2: return 0xdf;  // Greek Small Letter Beta
    case 0x03b4: return 0x64;  // Greek Small Letter Delta
    case 0x03b5: return 0x65;  // Greek Small Letter Epsilon
    case 0x03bc: return 0xb5;  // Greek Small Letter Mu
    case 0x03c0: return 0x70;  // Greek Small Letter Pi
    case 0x03c3: return 0x73;  // Greek Small Letter Sigma
    case 0x03c4: return 0x74;  // Greek Small Letter Tau
    case 0x03c6: return 0x66;  // Greek Small Letter Phi
    case 0x04bb: return 0x68;  // Cyrillic Small Letter Shha
    case 0x0589: return 0x3a;  // Armenian Full Stop
    case 0x066a: return 0x25;  // Arabic Percent Sign
    case 0x2000: return 0x20;  // En Quad
    case 0x2001: return 0x20;  // Em Quad
    case 0x2002: return 0x20;  // En Space
    case 0x2003: return 0x20;  // Em Space
    case 0x2004: return 0x20;  // Three-Per-Em Space
    case 0x2005: return 0x20;  // Four-Per-Em Space
    case 0x2006: return 0x20;  // Six-Per-Em Space
    case 0x2010: return 0x2d;  // Hyphen
    case 0x2011: return 0x2d;  // Non-Breaking Hyphen
    case 0x2013: return 0x96;  // En Dash
    case 0x2014: return 0x97;  // Em Dash
    case 0x2017: return 0x3d;  // Double Low Line
    case 0x2018: return 0x91;  // Left Single Quotation Mark
    case 0x2019: return 0x92;  // Right Single Quotation Mark
    case 0x201a: return 0x82;  // Single Low-9 Quotation Mark
    case 0x201c: return 0x93;  // Left Double Quotation Mark
    case 0x201d: return 0x94;  // Right Double Quotation Mark
    case 0x201e: return 0x84;  // Double Low-9 Quotation Mark
    case 0x2020: return 0x86;  // Dagger
    case 0x2021: return 0x87;  // Double Dagger
    case 0x2022: return 0x95;  // Bullet
    case 0x2024: return 0xb7;  // One Dot Leader
    case 0x2026: return 0x85;  // Horizontal Ellipsis
    case 0x2030: return 0x89;  // Per Mille Sign
    case 0x2032: return 0x27;  // Prime
    case 0x2035: return 0x60;  // Reversed Prime
    case 0x2039: return 0x8b;  // Single Left-Pointing Angle Quotation Mark
    case 0x203a: return 0x9b;  // Single Right-Pointing Angle Quotation Mark
    case 0x2044: return 0x2f;  // Fraction Slash
    case 0x2070: return 0xb0;  // Superscript Zero
    case 0x2074: return 0x34;  // Superscript Four
    case 0x2075: return 0x35;  // Superscript Five
    case 0x2076: return 0x36;  // Superscript Six
    case 0x2077: return 0x37;  // Superscript Seven
    case 0x2078: return 0x38;  // Superscript Eight
    case 0x207f: return 0x6e;  // Superscript Latin Small Letter N
    case 0x2080: return 0x30;  // Subscript Zero
    case 0x2081: return 0x31;  // Subscript One
    case 0x2082: return 0x32;  // Subscript Two
    case 0x2083: return 0x33;  // Subscript Three
    case 0x2084: return 0x34;  // Subscript Four
    case 0x2085: return 0x35;  // Subscript Five
    case 0x2086: return 0x36;  // Subscript Six
    case 0x2087: return 0x37;  // Subscript Seven
    case 0x2088: return 0x38;  // Subscript Eight
    case 0x2089: return 0x39;  // Subscript Nine
    case 0x20ac: return 0x80;  // Euro Sign
    case 0x20a1: return 0xa2;  // Colon Sign
    case 0x20a4: return 0xa3;  // Lira Sign
    case 0x20a7: return 0x50;  // Peseta Sign
    case 0x2102: return 0x43;  // Double-Struck Capital C
    case 0x2107: return 0x45;  // Euler Constant
    case 0x210a: return 0x67;  // Script Small G
    case 0x210b: return 0x48;  // Script Capital H
    case 0x210c: return 0x48;  // Black-Letter Capital H
    case 0x210d: return 0x48;  // Double-Struck Capital H
    case 0x210e: return 0x68;  // Planck Constant
    case 0x2110: return 0x49;  // Script Capital I
    case 0x2111: return 0x49;  // Black-Letter Capital I
    case 0x2112: return 0x4c;  // Script Capital L
    case 0x2113: return 0x6c;  // Script Small L
    case 0x2115: return 0x4e;  // Double-Struck Capital N
    case 0x2118: return 0x50;  // Script Capital P
    case 0x2119: return 0x50;  // Double-Struck Capital P
    case 0x211a: return 0x51;  // Double-Struck Capital Q
    case 0x211b: return 0x52;  // Script Capital R
    case 0x211c: return 0x52;  // Black-Letter Capital R
    case 0x211d: return 0x52;  // Double-Struck Capital R
    case 0x2122: return 0x99;  // Trade Mark Sign
    case 0x2124: return 0x5a;  // Double-Struck Capital Z
    case 0x2128: return 0x5a;  // Black-Letter Capital Z
    case 0x212a: return 0x4b;  // Kelvin Sign
    case 0x212b: return 0xc5;  // Angstrom Sign
    case 0x212c: return 0x42;  // Script Capital B
    case 0x212d: return 0x43;  // Black-Letter Capital C
    case 0x212e: return 0x65;  // Estimated Symbol
    case 0x212f: return 0x65;  // Script Small E
    case 0x2130: return 0x45;  // Script Capital E
    case 0x2131: return 0x46;  // Script Capital F
    case 0x2133: return 0x4d;  // Script Capital M
    case 0x2134: return 0x6f;  // Script Small O
    case 0x2205: return 0xd8;  // Empty Set
    case 0x2212: return 0x2d;  // Minus Sign
    case 0x2213: return 0xb1;  // Minus-Or-Plus Sign
    case 0x2215: return 0x2f;  // Division Slash
    case 0x2216: return 0x5c;  // Set Minus
    case 0x2217: return 0x2a;  // Asterisk Operator
    case 0x2218: return 0xb0;  // Ring Operator
    case 0x2219: return 0xb7;  // Bullet Operator
    case 0x221a: return 0x76;  // Square Root
    case 0x221e: return 0x38;  // Infinity
    case 0x2223: return 0x7c;  // Divides
    case 0x2229: return 0x6e;  // Intersection
    case 0x2236: return 0x3a;  // Ratio
    case 0x223c: return 0x7e;  // Tilde Operator
    case 0x2248: return 0x98;  // Almost Equal To
    case 0x2261: return 0x3d;  // Identical To
    case 0x2264: return 0x3d;  // Less-Than Or Equal To
    case 0x2265: return 0x3d;  // Greater-Than Or Equal To
    case 0x226a: return 0xab;  // Much Less-Than
    case 0x226b: return 0xbb;  // Much Greater-Than
    case 0x22c5: return 0xb7;  // Dot Operator
    case 0x2302: return 0xa6;  // House
    case 0x2303: return 0x5e;  // Up Arrowhead
    case 0x2310: return 0xac;  // Reversed Not Sign
    case 0x2320: return 0x28;  // Top Half Integral
    case 0x2321: return 0x29;  // Bottom Half Integral
    case 0x2329: return 0x3c;  // Left-Pointing Angle Bracket
    case 0x232a: return 0x3e;  // Right-Pointing Angle Bracket
    case 0x2500: return 0x2d;  // Box Drawings Light Horizontal
    case 0x2502: return 0xa6;  // Box Drawings Light Vertical
    case 0x250c: return 0x2b;  // Box Drawings Light Down And Right
    case 0x2510: return 0x2b;  // Box Drawings Light Down And Left
    case 0x2514: return 0x2b;  // Box Drawings Light Up And Right
    case 0x2518: return 0x2b;  // Box Drawings Light Up And Left
    case 0x251c: return 0x2b;  // Box Drawings Light Vertical And Right
    case 0x2524: return 0xa6;  // Box Drawings Light Vertical And Left
    case 0x252c: return 0x2d;  // Box Drawings Light Down And Horizontal
    case 0x2534: return 0x2d;  // Box Drawings Light Up And Horizontal
    case 0x253c: return 0x2b;  // Box Drawings Light Vertical And Horizontal
    case 0x2550: return 0x2d;  // Box Drawings Double Horizontal
    case 0x2551: return 0xa6;  // Box Drawings Double Vertical
    case 0x2552: return 0x2b;  // Box Drawings Down Single And Right Double
    case 0x2553: return 0x2b;  // Box Drawings Down Double And Right Single
    case 0x2554: return 0x2b;  // Box Drawings Double Down And Right
    case 0x2555: return 0x2b;  // Box Drawings Down Single And Left Double
    case 0x2556: return 0x2b;  // Box Drawings Down Double And Left Single
    case 0x2557: return 0x2b;  // Box Drawings Double Down And Left
    case 0x2558: return 0x2b;  // Box Drawings Up Single And Right Double
    case 0x2559: return 0x2b;  // Box Drawings Up Double And Right Single
    case 0x255a: return 0x2b;  // Box Drawings Double Up And Right
    case 0x255b: return 0x2b;  // Box Drawings Up Single And Left Double
    case 0x255c: return 0x2b;  // Box Drawings Up Double And Left Single
    case 0x255d: return 0x2b;  // Box Drawings Double Up And Left
    case 0x255e: return 0xa6;  // Box Drawings Vertical Single And Right Double
    case 0x255f: return 0xa6;  // Box Drawings Vertical Double And Right Single
    case 0x2560: return 0xa6;  // Box Drawings Double Vertical And Right
    case 0x2561: return 0xa6;  // Box Drawings Vertical Single And Left Double
    case 0x2562: return 0xa6;  // Box Drawings Vertical Double And Left Single
    case 0x2563: return 0xa6;  // Box Drawings Double Vertical And Left
    case 0x2564: return 0x2d;  // Box Drawings Down Single And Horizontal Double
    case 0x2565: return 0x2d;  // Box Drawings Down Double And Horizontal Single
    case 0x2566: return 0x2d;  // Box Drawings Double Down And Horizontal
    case 0x2567: return 0x2d;  // Box Drawings Up Single And Horizontal Double
    case 0x2568: return 0x2d;  // Box Drawings Up Double And Horizontal Single
    case 0x2569: return 0x2d;  // Box Drawings Double Up And Horizontal
    case 0x256a: return 0x2b;  // Box Drawings Vertical Single And Horizontal Double
    case 0x256b: return 0x2b;  // Box Drawings Vertical Double And Horizontal Single
    case 0x256c: return 0x2b;  // Box Drawings Double Vertical And Horizontal
    case 0x2580: return 0xaf;  // Upper Half Block
    case 0x2584: return 0x5f;  // Lower Half Block
    case 0x2588: return 0xa6;  // Full Block
    case 0x258c: return 0xa6;  // Left Half Block
    case 0x2590: return 0xa6;  // Right Half Block
    case 0x2591: return 0xa6;  // Light Shade
    case 0x2592: return 0xa6;  // Medium Shade
    case 0x2593: return 0xa6;  // Dark Shade
    case 0x25a0: return 0xa6;  // Black Square
    case 0x263c: return 0xa4;  // White Sun With Rays
    case 0x2758: return 0x7c;  // Light Vertical Bar
    case 0x3000: return 0x20;  // Ideographic Space
    case 0x3008: return 0x3c;  // Left Angle Bracket
    case 0x3009: return 0x3e;  // Right Angle Bracket
    case 0x300a: return 0xab;  // Left Double Angle Bracket
    case 0x300b: return 0xbb;  // Right Double Angle Bracket
    case 0x301a: return 0x5b;  // Left White Square Bracket
    case 0x301b: return 0x5d;  // Right White Square Bracket
    case 0x30fb: return 0xb7;  // Katakana Middle Dot
    case 0xff01: return 0x21;  // Fullwidth Exclamation Mark
    case 0xff02: return 0x22;  // Fullwidth Quotation Mark
    case 0xff03: return 0x23;  // Fullwidth Number Sign
    case 0xff04: return 0x24;  // Fullwidth Dollar Sign
    case 0xff05: return 0x25;  // Fullwidth Percent Sign
    case 0xff06: return 0x26;  // Fullwidth Ampersand
    case 0xff07: return 0x27;  // Fullwidth Apostrophe
    case 0xff08: return 0x28;  // Fullwidth Left Parenthesis
    case 0xff09: return 0x29;  // Fullwidth Right Parenthesis
    case 0xff0a: return 0x2a;  // Fullwidth Asterisk
    case 0xff0b: return 0x2b;  // Fullwidth Plus Sign
    case 0xff0c: return 0x2c;  // Fullwidth Comma
    case 0xff0d: return 0x2d;  // Fullwidth Hyphen-Minus
    case 0xff0e: return 0x2e;  // Fullwidth Full Stop
    case 0xff0f: return 0x2f;  // Fullwidth Solidus
    case 0xff10: return 0x30;  // Fullwidth Digit Zero
    case 0xff11: return 0x31;  // Fullwidth Digit One
    case 0xff12: return 0x32;  // Fullwidth Digit Two
    case 0xff13: return 0x33;  // Fullwidth Digit Three
    case 0xff14: return 0x34;  // Fullwidth Digit Four
    case 0xff15: return 0x35;  // Fullwidth Digit Five
    case 0xff16: return 0x36;  // Fullwidth Digit Six
    case 0xff17: return 0x37;  // Fullwidth Digit Seven
    case 0xff18: return 0x38;  // Fullwidth Digit Eight
    case 0xff19: return 0x39;  // Fullwidth Digit Nine
    case 0xff1a: return 0x3a;  // Fullwidth Colon
    case 0xff1b: return 0x3b;  // Fullwidth Semicolon
    case 0xff1c: return 0x3c;  // Fullwidth Less-Than Sign
    case 0xff1d: return 0x3d;  // Fullwidth Equals Sign
    case 0xff1e: return 0x3e;  // Fullwidth Greater-Than Sign
    case 0xff1f: return 0x3f;  // Fullwidth Question Mark
    case 0xff20: return 0x40;  // Fullwidth Commercial At
    case 0xff21: return 0x41;  // Fullwidth Latin Capital Letter A
    case 0xff22: return 0x42;  // Fullwidth Latin Capital Letter B
    case 0xff23: return 0x43;  // Fullwidth Latin Capital Letter C
    case 0xff24: return 0x44;  // Fullwidth Latin Capital Letter D
    case 0xff25: return 0x45;  // Fullwidth Latin Capital Letter E
    case 0xff26: return 0x46;  // Fullwidth Latin Capital Letter F
    case 0xff27: return 0x47;  // Fullwidth Latin Capital Letter G
    case 0xff28: return 0x48;  // Fullwidth Latin Capital Letter H
    case 0xff29: return 0x49;  // Fullwidth Latin Capital Letter I
    case 0xff2a: return 0x4a;  // Fullwidth Latin Capital Letter J
    case 0xff2b: return 0x4b;  // Fullwidth Latin Capital Letter K
    case 0xff2c: return 0x4c;  // Fullwidth Latin Capital Letter L
    case 0xff2d: return 0x4d;  // Fullwidth Latin Capital Letter M
    case 0xff2e: return 0x4e;  // Fullwidth Latin Capital Letter N
    case 0xff2f: return 0x4f;  // Fullwidth Latin Capital Letter O
    case 0xff30: return 0x50;  // Fullwidth Latin Capital Letter P
    case 0xff31: return 0x51;  // Fullwidth Latin Capital Letter Q
    case 0xff32: return 0x52;  // Fullwidth Latin Capital Letter R
    case 0xff33: return 0x53;  // Fullwidth Latin Capital Letter S
    case 0xff34: return 0x54;  // Fullwidth Latin Capital Letter T
    case 0xff35: return 0x55;  // Fullwidth Latin Capital Letter U
    case 0xff36: return 0x56;  // Fullwidth Latin Capital Letter V
    case 0xff37: return 0x57;  // Fullwidth Latin Capital Letter W
    case 0xff38: return 0x58;  // Fullwidth Latin Capital Letter X
    case 0xff39: return 0x59;  // Fullwidth Latin Capital Letter Y
    case 0xff3a: return 0x5a;  // Fullwidth Latin Capital Letter Z
    case 0xff3b: return 0x5b;  // Fullwidth Left Square Bracket
    case 0xff3c: return 0x5c;  // Fullwidth Reverse Solidus
    case 0xff3d: return 0x5d;  // Fullwidth Right Square Bracket
    case 0xff3e: return 0x5e;  // Fullwidth Circumflex Accent
    case 0xff3f: return 0x5f;  // Fullwidth Low Line
    case 0xff40: return 0x60;  // Fullwidth Grave Accent
    case 0xff41: return 0x61;  // Fullwidth Latin Small Letter A
    case 0xff42: return 0x62;  // Fullwidth Latin Small Letter B
    case 0xff43: return 0x63;  // Fullwidth Latin Small Letter C
    case 0xff44: return 0x64;  // Fullwidth Latin Small Letter D
    case 0xff45: return 0x65;  // Fullwidth Latin Small Letter E
    case 0xff46: return 0x66;  // Fullwidth Latin Small Letter F
    case 0xff47: return 0x67;  // Fullwidth Latin Small Letter G
    case 0xff48: return 0x68;  // Fullwidth Latin Small Letter H
    case 0xff49: return 0x69;  // Fullwidth Latin Small Letter I
    case 0xff4a: return 0x6a;  // Fullwidth Latin Small Letter J
    case 0xff4b: return 0x6b;  // Fullwidth Latin Small Letter K
    case 0xff4c: return 0x6c;  // Fullwidth Latin Small Letter L
    case 0xff4d: return 0x6d;  // Fullwidth Latin Small Letter M
    case 0xff4e: return 0x6e;  // Fullwidth Latin Small Letter N
    case 0xff4f: return 0x6f;  // Fullwidth Latin Small Letter O
    case 0xff50: return 0x70;  // Fullwidth Latin Small Letter P
    case 0xff51: return 0x71;  // Fullwidth Latin Small Letter Q
    case 0xff52: return 0x72;  // Fullwidth Latin Small Letter R
    case 0xff53: return 0x73;  // Fullwidth Latin Small Letter S
    case 0xff54: return 0x74;  // Fullwidth Latin Small Letter T
    case 0xff55: return 0x75;  // Fullwidth Latin Small Letter U
    case 0xff56: return 0x76;  // Fullwidth Latin Small Letter V
    case 0xff57: return 0x77;  // Fullwidth Latin Small Letter W
    case 0xff58: return 0x78;  // Fullwidth Latin Small Letter X
    case 0xff59: return 0x79;  // Fullwidth Latin Small Letter Y
    case 0xff5a: return 0x7a;  // Fullwidth Latin Small Letter Z
    case 0xff5b: return 0x7b;  // Fullwidth Left Curly Bracket
    case 0xff5c: return 0x7c;  // Fullwidth Vertical Line
    case 0xff5d: return 0x7d;  // Fullwidth Right Curly Bracket
    case 0xff5e: return 0x7e;  // Fullwidth Tilde
    // Not in the best fit mapping, but RC uses these mappings too
    case 0x2007: return 0xA0;  // Figure Space
    case 0x2008: return ' ';  // Punctuation Space
    case 0x2009: return ' ';  // Thin Space
    case 0x200A: return ' ';  // Hair Space
    case 0x2012: return '-';  // Figure Dash
    case 0x2015: return '-';  // Horizontal Bar
    case 0x201B: return '\'';  // Single High-reversed-9 Quotation Mark
    case 0x201F: return '"';  // Double High-reversed-9 Quotation Mark
    case 0x202F: return 0xA0;  // Narrow No-Break Space
    case 0x2033: return '"';  // Double Prime
    case 0x2036: return '"';  // Reversed Double Prime
    default: return std::nullopt;
    }
}

} // namespace windows1252
} // namespace rc
