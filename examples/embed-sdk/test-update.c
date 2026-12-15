/* Fresh process for each boot. Never accept a frame from a failed trial. */
#include <tilefinch/application.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "update:%d %s\n", __LINE__, #x); return 1; } } while (0)
int main(int argc, char **argv)
{
    CHECK(argc == 4 || argc == 5);
    static const char html[] = "<title>Factory</title><p>Fallback</p><script>tilefinch.ready()</script>";
    TilefinchAppAsset entry = {"/index.html","text/html",html,sizeof html - 1};
    TilefinchAppConfig factory = {sizeof factory,&entry,1,NULL,NULL};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    cfg.context = tilefinch_app_store_create(16u<<20,NULL,&factory,argv[1]);
    CHECK(cfg.context && !tilefinch_app_store_create(16u<<20,NULL,&factory,argv[1]));
    CHECK(!tilefinch_view_create(&cfg,NULL,0));
    TilefinchApp *app = tilefinch_app_create(&cfg,NULL,600);
    CHECK(app);
    const char *state = argc == 5 ? argv[4] : "";
    const char saved[] = "panel\0settings";
    char buffer[32] = "unchanged";
    size_t size = 42;
    CHECK(tilefinch_app_state_save(app,7,saved,sizeof saved)==TILEFINCH_STATE_REFUSED);
    if (*state) {
        TilefinchStateResult r=tilefinch_app_state_load(app,7,buffer,sizeof buffer,&size);
        if (!strcmp(state,"save") || !strcmp(state,"broken")) {
            CHECK(r==(!strcmp(state,"save") ? TILEFINCH_STATE_MISSING : TILEFINCH_STATE_INVALID));
            CHECK(size==42 && !strcmp(buffer,"unchanged"));
        } else {
            CHECK(r==TILEFINCH_STATE_OK && size==sizeof saved && !memcmp(buffer,saved,size));
            CHECK(tilefinch_app_state_load(app,8,buffer,sizeof buffer,&size)==TILEFINCH_STATE_VERSION);
            CHECK(tilefinch_app_state_load(app,7,buffer,1,&size)==TILEFINCH_STATE_REFUSED);
        }
    }
    if (!strcmp(argv[3],"watchdog")) tilefinch_app_set_watchdog(app,100);
    TilefinchBundleSource source;
    TilefinchAppFault fault;
    if (!strcmp(argv[3],"interrupt")) {
        CHECK(tilefinch_app_update_result(app,&source,&fault)==TILEFINCH_UPDATE_PENDING);
        CHECK(source==TILEFINCH_BUNDLE_TRIAL);
    } else {
        bool ready=false;
        for (int i=0;i<180 && !ready;i++) {
            TilefinchStep step=tilefinch_app_step(app,16,NULL,NULL);
            CHECK(step.paint!=TILEFINCH_PAINT_FAILED);
            ready=step.paint==TILEFINCH_PAINT_READY;
            CHECK(ready == (step.frame.pixels!=NULL));
        }
        char title[64];
        CHECK(ready && tilefinch_view_title(tilefinch_app_view(app),title,sizeof title));
        CHECK(!strcmp(title,argv[2]));
        TilefinchUpdateResult result=tilefinch_app_update_result(app,&source,&fault);
        CHECK(source==(!strcmp(title,"Factory") ? TILEFINCH_BUNDLE_BUILTIN : TILEFINCH_BUNDLE_ACTIVE));
        if (!strcmp(argv[3],"timeout") || !strcmp(argv[3],"throw")) {
            CHECK(result==TILEFINCH_UPDATE_START_FAILED);
            CHECK(fault==(!strcmp(argv[3],"timeout") ? TILEFINCH_APP_READY_TIMEOUT : TILEFINCH_APP_SCRIPT_FAILED));
            CHECK(tilefinch_app_status(app).generation>1);
        } else if (!strcmp(argv[3],"watchdog")) {
            CHECK(result==TILEFINCH_UPDATE_START_FAILED && fault==TILEFINCH_APP_WATCHDOG);
        } else if (!strcmp(argv[3],"invalid")) CHECK(result==TILEFINCH_UPDATE_INVALID);
        else if (!strcmp(argv[3],"confirmed")) CHECK(result==TILEFINCH_UPDATE_CONFIRMED);
        else if (!strcmp(argv[3],"memory")) CHECK(result==TILEFINCH_UPDATE_MEMORY);
        else if (!strcmp(argv[3],"io")) CHECK(result==TILEFINCH_UPDATE_IO);
        else if (!strcmp(argv[3],"interrupted")) CHECK(result==TILEFINCH_UPDATE_INTERRUPTED);
        else CHECK(result==TILEFINCH_UPDATE_NONE);
        if (!strcmp(state,"save"))
            CHECK(tilefinch_app_state_save(app,7,saved,sizeof saved)==TILEFINCH_STATE_OK);
        if (!strcmp(state,"refuse")) {
            CHECK(tilefinch_app_state_save(app,7,"other",5)==TILEFINCH_STATE_IO);
            CHECK(tilefinch_app_state_save(app,7,"",TILEFINCH_APP_STATE_MAX+1)==TILEFINCH_STATE_REFUSED);
        }
        if (!strcmp(title,"Controls")) {
            TilefinchView *v=tilefinch_app_view(app);
            TilefinchSnapshot snapshot;
            const struct { int delta; bool groups; unsigned consumed; const char *label; } cases[]={
                {1,false,1,"First"}, {1,false,1,"Last"}, {1,false,1,"First"},
                {-1,false,1,"Last"}, {99,false,16,"Last"}, {1,true,1,"Other"},
                {-1,true,1,"Last"}, {0,false,0,"Last"}
            };
            for (size_t i=0;i<sizeof cases/sizeof *cases;i++) {
                CHECK(tilefinch_view_dial(v,cases[i].delta,cases[i].groups)==cases[i].consumed);
                CHECK(tilefinch_view_snapshot(v,&snapshot));
                CHECK(!strcmp(snapshot.focus_label,cases[i].label));
            }
            CHECK(tilefinch_app_restart(app));
            for (int i=0;i<80 && tilefinch_app_status(app).phase!=TILEFINCH_APP_RUNNING;i++)
                CHECK(tilefinch_app_step(app,16,NULL,NULL).paint!=TILEFINCH_PAINT_FAILED);
            CHECK(tilefinch_view_title(tilefinch_app_view(app),title,sizeof title));
            CHECK(!strcmp(title,"Controls"));
        }
    }
    TilefinchMemory mem;
    CHECK(tilefinch_app_destroy(app));
    CHECK(tilefinch_context_memory(cfg.context,&mem) && !mem.views && !mem.current_bytes);
    CHECK(tilefinch_context_destroy(cfg.context));
    return 0;
}
