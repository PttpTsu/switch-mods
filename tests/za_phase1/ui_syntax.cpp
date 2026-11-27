#include "bag_browser_ui.h"
void compile_ui() {
    za_bag::render_browser([](za_bag::Entry&)->bool{return false;}, [](int,int){});
}
