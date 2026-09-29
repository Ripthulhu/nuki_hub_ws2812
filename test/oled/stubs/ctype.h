#pragma once
inline int toupper(int x) { return x >= 'a' && x <= 'z' ? x - 'a' + 'A' : x; }
