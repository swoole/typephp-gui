#include <phpx.h>
#include <cstdlib>

php::Int php_desktop_dev_build() {
#ifdef TYPEPHP_DESKTOP_DEV
    return 1;
#else
    return 0;
#endif
}

php::String php_desktop_dev_root() {
#ifdef TYPEPHP_DESKTOP_DEV
    const char *root = std::getenv("TYPEPHP_DESKTOP_UI");
    if (root) return php::String(root);
#endif
    return php::String("");
}
