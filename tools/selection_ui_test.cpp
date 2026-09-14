#include "ui_selection.hpp"
#include <cassert>
int main(){photon::SelectionReveal r;assert(r.update("a",{2})==2);assert(r.update("a",{2})==-1);assert(r.update("a",{2,7})==7);assert(r.update("a",{})==-1);assert(r.update("a",{7})==7);assert(r.update("b",{7})==7);assert(r.contains("FRAME","FRAME/HEAD/EYES"));assert(!r.contains("FRAME","FRAMEWORK"));assert(!r.contains("FRAME/HEAD","FRAME/BODY"));assert(r.contains("FRAME/HEAD","FRAME/HEAD"));assert(r.update("b",{7},1)==7);assert(r.update("b",{7},1)==-1);}
