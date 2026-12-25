// Quick settings > Shader (menu_host.c's opt_set): a shader that came up is kept for the system; one this image can't
// show (no shader files, no GL) is not, or every later start would try it again. menu_host.c is built into the test (its
// functions are static); the linker drops the parts not called here.
//   make test
#include <unistd.h>

#include "../src/menu_host.c"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static bool available;
static const char* shown = "";
bool bf_video_shader(const char* name) { shown = available ? name : ""; return available; }
void bf_video_shader_off(void) { shown = ""; }
const char* bf_video_shader_name(void) { return shown; }
void bf_video_set_scale(enum bf_scale s) { (void)s; }
enum bf_scale bf_video_get_scale(void) { return BF_SCALE_FIT; }
const char* bf_system(void) { return "gba"; }

int main(void)
{
    char d[] = "/tmp/bf-test-menu-shader.XXXXXX", f[64];
    CHECK(mkdtemp(d) != NULL);
    setenv("BANANAFRONT_DATA", d, 1);

    available = false;
    opt_set(NULL, 0, 1);
    CHECK(opt_get(NULL, 0) == 0);
    CHECK(bf_shader_load(d, "gba") == -1);  // not shown, not kept

    available = true;
    opt_set(NULL, 0, 2);
    CHECK(opt_get(NULL, 0) == 2);
    CHECK(bf_shader_load(d, "gba") == 2);
    opt_set(NULL, 0, 0);
    CHECK(opt_get(NULL, 0) == 0);
    CHECK(bf_shader_load(d, "gba") == 0);  // Off is a choice: kept

    snprintf(f, sizeof f, "%s/picture.conf", d);
    unlink(f);
    rmdir(d);
    if (fails) { fprintf(stderr, "%d failed\n", fails); return 1; }
    printf("menu shader tests passed\n");
    return 0;
}
