/* TAP Live. SDL2 on the TrimUI Brick. */
#include <SDL2/SDL.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>
#include "tap.h"

#define BG     0x101418
#define TEXT   0xF0F2F4
#define DIM    0xBCC6CE
#define FOCUS  0x193B57
#define ACTIVE 0x7CE5AA

static SDL_Renderer *screen;
static SDL_Texture *font;
static SDL_AudioDeviceID device;
static Tap synth;
static int row, key=1, variation=20, interval=100, original, running, holding;
static int redraw=1, done;
static int first_hold;
static double total_us, peak_us;
static unsigned renders;

/* Both readings use the combined time of all online cores as 100%. */
static char cpu_line[48]="App CPU --       Device CPU --";

static void sample_cpu(void) {
    static double prev_total, prev_idle, prev_app;
    double user, nice, system, idle, wait, irq, soft, steal;
    struct rusage usage;
    long hz=sysconf(_SC_CLK_TCK);
    FILE *f=fopen("/proc/stat","r");
    int fields=f ? fscanf(f,"cpu %lf %lf %lf %lf %lf %lf %lf %lf",
                           &user,&nice,&system,&idle,&wait,&irq,&soft,&steal) : 0;
    if(f) fclose(f);
    if(fields!=8 || hz<=0 || getrusage(RUSAGE_SELF,&usage)!=0) {
        strcpy(cpu_line,"CPU unavailable");
        prev_total=0;
        return;
    }
    idle+=wait;
    double total=user+nice+system+idle+irq+soft+steal;
    double app=usage.ru_utime.tv_sec+usage.ru_stime.tv_sec+
               (usage.ru_utime.tv_usec+usage.ru_stime.tv_usec)/1e6;
    if(prev_total && total>prev_total) {
        double elapsed=total-prev_total;
        double pct=100*(app-prev_app)*hz/elapsed;
        double busy=100*(1-(idle-prev_idle)/elapsed);
        snprintf(cpu_line,sizeof cpu_line,"App CPU %.2f%%   Device CPU %.1f%%",
                 SDL_clamp(pct,0,100),SDL_clamp(busy,0,100));
    }
    prev_total=total;
    prev_idle=idle;
    prev_app=app;
}

/* Main thread prepares one sound ahead. The SDL thread only mixes PCM.
   All shared state below is accessed with the device locked or in its callback. */
static struct {
    int mix[TAP_MAX], head;
    int16_t next[TAP_MAX];
    int n, left, spacing, cycle[12], next_cycle, late;
    unsigned played, misses;
} audio;

static int frames(int ms) { return (ms*TAP_RATE+500)/1000; }

static void mix_tap(const int16_t *pcm,int n,int cycle) {
    for(int i=0;i<n;i++) audio.mix[(audio.head+i)%TAP_MAX]+=pcm[i]*2;
    audio.played++;
    if(cycle>=0) audio.cycle[cycle]=(audio.cycle[cycle]+1)%5;
}

static void callback(void *unused, Uint8 *stream, int bytes) {
    (void)unused;
    int16_t *out=(int16_t *)stream;
    for(int i=0;i<bytes/4;i++) {
        if(audio.spacing && audio.left==0) {
            if(audio.n) {
                mix_tap(audio.next,audio.n,audio.next_cycle);
                audio.n=audio.late=0;
                audio.left=audio.spacing;
            } else if(!audio.late) {
                audio.late=1;
                audio.misses++;
            }
        }
        if(audio.left>0) audio.left--;
        int x=audio.mix[audio.head];
        audio.mix[audio.head]=0;
        audio.head=(audio.head+1)%TAP_MAX;
        int16_t s=(int16_t)(x>32767?32767:x< -32768?-32768:x);
        *out++=s;
        *out++=s;
    }
}

static void reset_stats(void) {
    renders=0;
    total_us=peak_us=0;
    SDL_LockAudioDevice(device);
    audio.played=audio.misses=0;
    SDL_UnlockAudioDevice(device);
    redraw=1;
}

static int generate(int take) {
    Uint64 start=SDL_GetPerformanceCounter();
    int n=original?tap_original(&synth,key,take):tap_play(&synth,key,variation,0);
    double us=(SDL_GetPerformanceCounter()-start)*1e6/SDL_GetPerformanceFrequency();
    total_us+=us;
    if(us>peak_us) peak_us=us;
    renders++;
    return n;
}

static void stop(void) {
    SDL_LockAudioDevice(device);
    audio.spacing=audio.left=audio.n=audio.late=0;
    SDL_UnlockAudioDevice(device);
    holding=running=first_hold=0;
    redraw=1;
}

/* First press starts on the next buffer. Hold uses NextUI's initial delay. */
static void start(int hold) {
    stop();
    holding=first_hold=hold;
    running=1;
    int n=generate(audio.cycle[key]);
    SDL_LockAudioDevice(device);
    mix_tap(synth.pcm,n,original?key:-1);
    audio.spacing=frames(interval);
    audio.left=frames(hold?300:interval);
    SDL_UnlockAudioDevice(device);
}

static void prepare(void) {
    SDL_LockAudioDevice(device);
    /* Avoid rendering a spare tap on a quick A press. */
    if(audio.left<=frames(70)) first_hold=0;
    int need=audio.n==0 && !first_hold, take=audio.cycle[key];
    SDL_UnlockAudioDevice(device);
    if(!need) return;
    int n=generate(take);
    SDL_LockAudioDevice(device);
    memcpy(audio.next,synth.pcm,n*sizeof(int16_t));
    audio.n=n;
    audio.next_cycle=original?key:-1;
    SDL_UnlockAudioDevice(device);
}

static void edit(int delta) {
    SDL_LockAudioDevice(device);
    int old_spacing=audio.spacing;
    switch(row) {
    case 0: key=(key+delta+12)%12; break;
    case 1: variation=SDL_clamp(variation+delta,0,100); original=0; break;
    case 2: interval=SDL_clamp(interval+5*delta,40,600); break;
    case 3: original=!original; break;
    }
    if(running) {
        audio.spacing=frames(interval);
        if(!first_hold && old_spacing!=audio.spacing && audio.left>0)
            audio.left=SDL_max(0,audio.left+audio.spacing-old_spacing);
        /* Don't discard a ready sound just before its playback deadline. */
        if(row!=2 && audio.left>frames(35)) audio.n=0;
    }
    SDL_UnlockAudioDevice(device);
    reset_stats();
    if(row==0 && !running) {
        int n=generate(audio.cycle[key]);
        SDL_LockAudioDevice(device);
        mix_tap(synth.pcm,n,original?key:-1);
        SDL_UnlockAudioDevice(device);
    }
}

static void fill(int y,int h,int rgb) {
    SDL_Rect rect={0,y,1024,h};
    SDL_SetRenderDrawColor(screen,rgb>>16,(rgb>>8)&255,rgb&255,255);
    SDL_RenderFillRect(screen,&rect);
}

static void text(int x,int y,int rgb,const char *str) {
    SDL_SetTextureColorMod(font,rgb>>16,(rgb>>8)&255,rgb&255);
    for(;*str;str++,x+=24) {
        int i=*str-32;
        SDL_Rect src={(i%16)*24,(i/16)*48,24,48},dst={x,y,24,48};
        SDL_RenderCopy(screen,font,&src,&dst);
    }
}

static void draw(void) {
    static const char *names[]={"Space","Letter","Delete","Wide"};
    static const char *pitch[]={"Low","Mid","High"};
    static const char *labels[]={"Sound","Variation","Interval","Mode"};
    char values[4][48],line[64];
    snprintf(values[0],48,"%c%d  %s / %s",'A'+key/3,1+key%3,names[key/3],pitch[key%3]);
    if(original) strcpy(values[1],"Off");
    else snprintf(values[1],48,"%d%%",variation);
    snprintf(values[2],48,"%d ms   %.1f / sec",interval,1000.0/interval);
    snprintf(values[3],48,"%s",original?"Original 5":"Random");
    SDL_LockAudioDevice(device);
    unsigned count=audio.played, misses=audio.misses;
    SDL_UnlockAudioDevice(device);
    fill(0,768,BG);
    text(32,14,TEXT,"TAP Live");
    text(680,14,running?ACTIVE:DIM,holding?"Hold A":running?"Repeating":"Stopped");
    for(int i=0;i<4;i++) {
        int y=82+i*64;
        if(row==i) fill(y,62,FOCUS);
        text(32,y+6,TEXT,labels[i]);
        text(388,y+6,TEXT,values[i]);
    }
    snprintf(line,sizeof line,"Synth avg %.3f ms   Max %.3f ms",
             renders?total_us/renders/1000:0,peak_us/1000);
    text(32,345,TEXT,line);
    snprintf(line,sizeof line,"Taps %u   Late %u",count,misses);
    text(32,397,misses?0xFFB779:DIM,line);
    text(32,449,TEXT,cpu_line);
    text(32,521,DIM,"Up/Down: row     Left/Right: change");
    text(32,578,TEXT,"A: tap / hold    X: toggle repeat");
    text(32,635,TEXT,"Y: switch mode   B: exit");
    text(32,692,DIM,"L/R: big step    Start: reset stats");
    SDL_RenderPresent(screen);
    redraw=0;
}

static int direction;
static Uint32 again;
static void move(void) {
    if(direction==SDL_HAT_UP || direction==SDL_HAT_DOWN) {
        row=(row+(direction==SDL_HAT_UP?3:1))%4;
        redraw=1;
    } else edit(direction==SDL_HAT_LEFT?-1:1);
}

static void hat(int value) {
    if(value==direction) return;
    direction=value;
    if(value) { move(); again=SDL_GetTicks()+300; }
}

/* NextUI tg5040 joystick IDs. */
static void button(int id,int down) {
    if(!down) {
        if(id==1 && holding) stop();
        return;
    }
    switch(id) {
    case 0: case 8: done=1; break;
    case 1: start(1); break;
    case 2: { int saved=row; row=3; edit(1); row=saved; break; }
    case 3: if(running) stop(); else start(0); break;
    case 4: case 5: edit((id==4?-1:1)*(row==0?3:10)); break;
    case 7: reset_stats(); break;
    }
}

static void event(SDL_Event e) {
    switch(e.type) {
    case SDL_QUIT: done=1; break;
    case SDL_JOYHATMOTION:
        if(e.jhat.hat==0) {
            int v=e.jhat.value;
            hat((v&SDL_HAT_UP)?SDL_HAT_UP:(v&SDL_HAT_DOWN)?SDL_HAT_DOWN:v);
        }
        break;
    case SDL_JOYBUTTONDOWN: case SDL_JOYBUTTONUP:
        button(e.jbutton.button,e.type==SDL_JOYBUTTONDOWN); break;
    case SDL_KEYDOWN: case SDL_KEYUP: {
        if(e.key.repeat) break;
        int down=e.type==SDL_KEYDOWN;
        switch(e.key.keysym.sym) {
        case SDLK_UP:    hat(down?SDL_HAT_UP:0); break;
        case SDLK_DOWN:  hat(down?SDL_HAT_DOWN:0); break;
        case SDLK_LEFT:  hat(down?SDL_HAT_LEFT:0); break;
        case SDLK_RIGHT: hat(down?SDL_HAT_RIGHT:0); break;
        case SDLK_ESCAPE: button(0,down); break;
        case SDLK_SPACE: button(1,down); break;
        case SDLK_y: button(2,down); break;
        case SDLK_x: button(3,down); break;
        case SDLK_RETURN: button(7,down); break;
        }
        break;
    }
    }
}

int main(int argc,char **argv) {
    (void)argc; (void)argv;
    if(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_AUDIO|SDL_INIT_JOYSTICK)<0) goto fail;
    SDL_ShowCursor(SDL_DISABLE);
    SDL_Window *window=SDL_CreateWindow("TAP Live",SDL_WINDOWPOS_UNDEFINED,SDL_WINDOWPOS_UNDEFINED,
                                        1024,768,SDL_WINDOW_SHOWN);
    if(!window) goto fail;
    screen=SDL_CreateRenderer(window,-1,0);
    if(!screen) goto fail;
    SDL_RenderSetLogicalSize(screen,1024,768);
    SDL_Surface *atlas=SDL_LoadBMP("font.bmp");
    if(!atlas) goto fail;
    font=SDL_CreateTextureFromSurface(screen,atlas);
    SDL_FreeSurface(atlas);
    if(!font || SDL_SetTextureBlendMode(font,SDL_BLENDMODE_ADD)<0) goto fail;
    int sticks=SDL_NumJoysticks();
    for(int i=0;i<sticks;i++) SDL_JoystickOpen(i);
    SDL_AudioSpec want={0},got;
    want.freq=TAP_RATE;
    want.format=AUDIO_S16SYS;
    want.channels=2;
    want.callback=callback;
    for(int frames_per_buffer=256; !device && frames_per_buffer<=1024; frames_per_buffer*=2) {
        want.samples=frames_per_buffer;
        device=SDL_OpenAudioDevice(NULL,0,&want,&got,0);
    }
    if(!device) goto fail;
    fprintf(stderr,"Video %s, joysticks %d, audio %s %d Hz / %u frames\n",
            SDL_GetCurrentVideoDriver(),sticks,SDL_GetCurrentAudioDriver(),got.freq,got.samples);
    tap_init(&synth,(uint32_t)SDL_GetPerformanceCounter());
    SDL_PauseAudioDevice(device,0);
    Uint32 refresh=0, cpu_due=SDL_GetTicks();
    while(!done) {
        SDL_Event e;
        while(SDL_PollEvent(&e)) event(e);
        Uint32 now=SDL_GetTicks();
        if(direction && SDL_TICKS_PASSED(now,again) && !(row==3 && (direction==SDL_HAT_LEFT || direction==SDL_HAT_RIGHT))) {
            move();
            again=now+100;
        }
        if(running) prepare();
        if(SDL_TICKS_PASSED(now,cpu_due)) {
            sample_cpu();
            cpu_due=now+1000;
            redraw=1;
        }
        if(redraw || (running && SDL_TICKS_PASSED(now,refresh))) {
            draw();
            refresh=now+250;
        }
        SDL_Delay(running?2:8);
    }
    SDL_CloseAudioDevice(device);
    SDL_DestroyTexture(font);
    SDL_DestroyRenderer(screen);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
fail:
    fprintf(stderr,"TAP Live: %s\n",SDL_GetError());
    SDL_Quit();
    return 1;
}
