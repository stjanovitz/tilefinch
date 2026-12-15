/* Exercise flash-like slots without a directory or any page filesystem. */
#include <tilefinch/testing.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"store:%d %s\n",__LINE__,#x); return 1; } } while (0)
#define OK TILEFINCH_APP_STORE_OK
#define ERROR TILEFINCH_APP_STORE_ERROR
#define MISSING TILEFINCH_APP_STORE_MISSING

typedef struct { size_t size; unsigned char data[4096]; } Slot;
typedef struct { bool locked, refuse; int blocks; Slot slots[4]; } Flash;
static bool acquire(void *p)
{
    Flash *f=p;
    if (f->locked) return false;
    return f->locked=true;
}
static void unlock(void *p) { ((Flash *)p)->locked=false; }
static TilefinchAppStoreResult read_slot(void *p,TilefinchAppSlot i,void *out,size_t n,size_t *size)
{
    Slot *s=&((Flash *)p)->slots[i];
    if (!s->size) return MISSING;
    if (out && n!=s->size) return ERROR;
    if (out) memcpy(out,s->data,n);
    *size=s->size;
    return OK;
}
static TilefinchAppStoreResult discard(void *p,TilefinchAppSlot i)
{
    Slot *s=&((Flash *)p)->slots[i];
    if (!s->size) return MISSING;
    s->size=0;
    return OK;
}
static TilefinchAppStoreResult move_slot(void *p,TilefinchAppSlot i,TilefinchAppSlot j)
{
    Flash *f=p;
    if (!f->slots[i].size) return MISSING;
    f->slots[j]=f->slots[i];
    return discard(p,i);
}
static TilefinchAppStoreResult save(void *p,const void *data,size_t n)
{
    Flash *f=p;
    Slot *s=&f->slots[TILEFINCH_SLOT_STATE];
    if (f->refuse || n>sizeof s->data) return ERROR;
    memcpy(s->data,data,n);
    s->size=n;
    return OK;
}
static void *resize_block(void *user,void *block,size_t bytes)
{
    Flash *f=user;
    if (!bytes) { free(block); --f->blocks; return NULL; }
    if (f->refuse) return NULL;
    bool first=!block;
    void *result=realloc(block,bytes);
    if (result && first) ++f->blocks;
    return result;
}
static bool stage(Flash *f,const char *path)
{
    FILE *file=fopen(path,"rb");
    if (!file) return false;
    Slot *s=&f->slots[TILEFINCH_SLOT_PENDING];
    s->size=fread(s->data,1,sizeof s->data,file);
    return !fclose(file) && s->size && s->size<sizeof s->data;
}
int main(int argc,char **argv)
{
    CHECK(argc==2 || argc==4);
    Flash f={0};
    const TilefinchAppStore store={sizeof store,&f,acquire,unlock,read_slot,move_slot,discard,save};
    const char html[]="<title>Base</title>Base<script>tilefinch.ready()</script>";
    const TilefinchAppAsset entry={"/index.html","text/html",html,sizeof html-1};
    const TilefinchAppConfig base={sizeof base,&entry,1,NULL,NULL};
    TilefinchViewConfig cfg;
    tilefinch_view_config_init(&cfg);
    if (argc==2) {
        /* The watcher staged One before startup. Wait for a second edit
           while this same runner holds the directory and current view. */
        cfg.context=tilefinch_app_store_create(16u<<20,NULL,&base,argv[1]);
        CHECK(cfg.context); /* Default update policy, like the hot reload guide. */
        TilefinchApp *live=tilefinch_app_create(&cfg,NULL,2000);
        TilefinchTest test={.app=live,.tick_ms=16,.max_steps=150};
        CHECK(tilefinch_test_wait(&test,"One",-1,0,0));
        CHECK(getchar()=='R' && tilefinch_app_reload_pending(live));
        CHECK(tilefinch_test_wait(&test,"Updated",-1,0,0));
        CHECK(tilefinch_app_update_result(live,NULL,NULL)==TILEFINCH_UPDATE_CONFIRMED);
        CHECK(!tilefinch_app_reload_pending(live));
        CHECK(tilefinch_app_destroy(live) && tilefinch_context_destroy(cfg.context));
        return 0;
    }
    cfg.context=tilefinch_app_store_open(16u<<20,NULL,&base,&store);
    CHECK(cfg.context && !tilefinch_app_store_open(16u<<20,NULL,&base,&store));
    CHECK(tilefinch_context_set_allocator(cfg.context,&f,resize_block));
    CHECK(tilefinch_app_update_policy(cfg.context,3,200));
    TilefinchApp *app=tilefinch_app_create(&cfg,NULL,2000);
    TilefinchTest t={.app=app,.tick_ms=16,.max_steps=150};
    CHECK(tilefinch_test_wait(&t,"Base",-1,0,0));
    CHECK(f.blocks>0 && !tilefinch_context_set_allocator(cfg.context,&f,resize_block));
    CHECK(!tilefinch_app_reload_pending(app));
    CHECK(stage(&f,argv[1]) && tilefinch_app_reload_pending(app));
    CHECK(tilefinch_test_wait(&t,"One",-1,0,0));
    CHECK(tilefinch_app_update_result(app,NULL,NULL)==TILEFINCH_UPDATE_PENDING);
    CHECK(!tilefinch_app_reload_pending(app));
    CHECK(tilefinch_app_state_save(app,1,"A",1)==TILEFINCH_STATE_REFUSED);
    CHECK(tilefinch_app_set_activity(app,TILEFINCH_APP_SUSPENDED));
    tilefinch_app_step(app,500,NULL,NULL);
    CHECK(tilefinch_app_set_activity(app,TILEFINCH_APP_FOREGROUND));
    tilefinch_app_step(app,500,NULL,NULL);
    CHECK(tilefinch_app_update_result(app,NULL,NULL)==TILEFINCH_UPDATE_PENDING);
    /* Short background ticks are batched, but never count as healthy
       foreground time when the next step drains them. */
    CHECK(tilefinch_app_set_activity(app,TILEFINCH_APP_BACKGROUND));
    tilefinch_app_step(app,100,NULL,NULL);
    tilefinch_app_step(app,80,NULL,NULL);
    CHECK(tilefinch_app_set_activity(app,TILEFINCH_APP_FOREGROUND));
    tilefinch_app_step(app,10,NULL,NULL);
    tilefinch_app_step(app,100,NULL,NULL);
    tilefinch_app_step(app,89,NULL,NULL);
    CHECK(tilefinch_app_update_result(app,NULL,NULL)==TILEFINCH_UPDATE_PENDING);
    tilefinch_app_step(app,1,NULL,NULL);
    CHECK(tilefinch_app_update_result(app,NULL,NULL)==TILEFINCH_UPDATE_CONFIRMED);
    CHECK(tilefinch_app_state_save(app,1,"A",1)==TILEFINCH_STATE_OK);
    f.refuse=true;
    CHECK(tilefinch_app_state_save(app,1,"B",1)==TILEFINCH_STATE_REFUSED);
    f.refuse=false;
    CHECK(stage(&f,argv[2]) && tilefinch_app_reload_pending(app));
    CHECK(tilefinch_test_wait(&t,"One",-1,0,0));
    CHECK(tilefinch_app_update_result(app,NULL,NULL)==TILEFINCH_UPDATE_INCOMPATIBLE);
    CHECK(stage(&f,argv[3]) && tilefinch_app_reload_pending(app));
    CHECK(tilefinch_test_wait(&t,"Broken",-1,0,0));
    CHECK(tilefinch_app_set_activity(app,TILEFINCH_APP_BACKGROUND));
    CHECK(tilefinch_test_wait(&t,"One",-1,0,0));
    CHECK(tilefinch_app_status(app).activity==TILEFINCH_APP_BACKGROUND);
    CHECK(tilefinch_app_update_result(app,NULL,NULL)==TILEFINCH_UPDATE_START_FAILED);
    char b=0;
    size_t n=0;
    CHECK(tilefinch_app_state_load(app,1,&b,1,&n)==TILEFINCH_STATE_OK && n==1 && b=='A');
    CHECK(tilefinch_app_destroy(app) && !f.blocks);
    CHECK(tilefinch_context_destroy(cfg.context) && !f.locked);
    return 0;
}
