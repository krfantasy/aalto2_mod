// loader_smoke <path to a bundle's Mach-O>: dlopen the file and resolve GetPluginFactory.
// Exit 0 when both work, 2 when dlopen fails (the dlerror text on stderr), 3 when the
// symbol is missing. Nothing is printed on success.

#include <dlfcn.h>
#include <stdio.h>

int main(int argc, char** argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s <path to a bundle's Mach-O>\n", argv[0]);
    return 1;
  }

  void* handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (handle == NULL) {
    fprintf(stderr, "%s\n", dlerror());
    return 2;
  }

  if (dlsym(handle, "GetPluginFactory") == NULL) {
    fprintf(stderr, "GetPluginFactory is missing: %s\n", dlerror());
    return 3;
  }

  return 0;
}
