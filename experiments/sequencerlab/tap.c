#include "tap.h"
#include <math.h>
#include "seeds.h"

static const double pi = 3.14159265358979323846;

/* MT19937 for the faint contact noise of the original Python patches.
   Random-mode events instead use a small independent xorshift stream. */
typedef struct { uint32_t v[624]; int pos; } Noise;
static void init_noise(Noise *n, const uint32_t *seed) {
    uint32_t *v = n->v;
    v[0] = 19650218u;
    for (int i=1; i<624; ++i)
        v[i] = 1812433253u * (v[i-1] ^ (v[i-1] >> 30)) + i;
    int i=1;
    for (int j=0; j<624; ++j) {
        v[i] = (v[i] ^ ((v[i-1] ^ (v[i-1] >> 30))*1664525u)) + seed[j%18] + j%18;
        if (++i==624) { v[0]=v[623]; i=1; }
    }
    for (int j=0; j<623; ++j) {
        v[i] = (v[i] ^ ((v[i-1] ^ (v[i-1] >> 30))*1566083941u)) - i;
        if (++i==624) { v[0]=v[623]; i=1; }
    }
    v[0]=0x80000000u;
    n->pos=624;
}
static uint32_t word(Noise *n) {
    if (n->pos==624) {
        for (int j=0; j<624; ++j) {
            uint32_t z=(n->v[j]&0x80000000u)|(n->v[(j+1)%624]&0x7fffffffu);
            n->v[j]=n->v[(j+397)%624]^(z>>1)^((z&1u)?0x9908b0dfu:0u);
        }
        n->pos=0;
    }
    uint32_t x=n->v[n->pos++];
    x^=x>>11;
    x^=(x<<7)&0x9d2c5680u;
    x^=(x<<15)&0xefc60000u;
    return x^(x>>18);
}
static double unit(Noise *n) {
    uint32_t a=word(n)>>5;
    return (a*67108864.0+(word(n)>>6))/9007199254740992.0;
}
static double random_signed(Tap *s) {
    uint32_t x=s->state;
    x^=x<<13; x^=x>>17; x^=x<<5;
    s->state=x;
    return x/2147483648.0-1.0;
}
void tap_init(Tap *s, uint32_t seed) {
    s->state=seed?seed:315u;
    s->cents=0;
}
static double sq(double x) { return x*x; }
static int render(Tap *s,int key,int take,double cents,double force,double width,double variation) {
    static const int base[]={1335,1790,722,331}, frames[]={882,309,706,3660};
    static const double gain[]={1,.84,1.22,1.56}, steps[]={-4,0,3};
    int r=key/3, n=frames[r];
    double ratio=pow(2,(steps[key%3]+cents/100)/12);
    double phase=2*pi*base[r]/1000, scale=pow(ratio,.55)/width;
    double *out=s->scratch, low=0, sum=0;
    s->cents=cents;
    Noise noise;
    init_noise(&noise,seeds[r*5+take]);
    double jitter=-.04+.08*unit(&noise);
    if (variation>0) jitter+=.09*variation*random_signed(s);
    for (int i=0;i<n;i++) {
        double ms=1000.*i/TAP_RATE,t=ms*scale,p=phase*ms*ratio,x;
        if (r==0) {
            double edge=(1-exp(-t/.26))*exp(-sq(t/2.32));
            double core=sin(p+.13*sin(p)*exp(-t/.9))+.27*sin(.71*p+.44);
            double ring=.063*sin(.74*p)+.046*sin(1.24*p+.9);
            x=edge*(core+.074*sin(2.32*p))+ring*exp(-t/6.5);
        } else if (r==1) {
            double env=(1-exp(-t/.14))*exp(-t/1.57);
            x=(sin(p+.18*(1-exp(-t/.5)))+.145*sin(1.27*p)+.06*sin(.81*p))*env;
            x*=fmax(0,fmin(1,(4.52-t)/1.6));
        } else if (r==2) {
            double env=exp(-sq((t-3.25)/2.14));
            x=sin(p+.02*sin(2*p))*env+.025*sin(p*1.055)*exp(-t/7);
        } else {
            double env=(1-exp(-t/.65))*exp(-sq(t/5.3));
            double body=sin(p+.38)+.48*sin(2.05*p)+.78*sin(2.95*p-.43);
            double tail=sin(p)+.27*sin(3.01*p+.57);
            x=body*env+.28*tail*exp(-t/20);
        }
        low+=.26*(2*unit(&noise)-1-low);
        x=tanh((1+jitter)*x+.008*low*exp(-t/2));
        out[i]=x*sq(fmin(1,fmin(ms/.24,(n-1-i)/(.21*n))));
        sum+=out[i];
    }
    double avg=sum*2/(n-1),peak=0,energy=0;
    for (int i=0;i<n;i++) {
        out[i]-=avg*sq(sin(pi*i/(n-1)));
        peak=fmax(peak,fabs(out[i]));
        energy+=sq(out[i]);
    }
    double volume=force*fmin(.35/peak,1.72*gain[r]/sqrt(energy));
    for (int i=0;i<n;i++) s->pcm[i]=(int16_t)round(out[i]*volume*32767);
    return n;
}
int tap_original(Tap *s,int key,int take) {
    static const double touches[][3]={{0,1,1},{-31,.956,1.044},{19,1.03,.965},
                                       {-12,.98,1.018},{37,1.014,.975}};
    if (!s||key<0||key>=12||take<0||take>=5) return 0;
    const double *v=touches[take];
    return render(s,key,take,v[0],v[1],v[2],0);
}
int tap_play(Tap *s,int key,int variation,double base_cents) {
    if (!s||key<0||key>=12||variation<0||variation>100||
        !isfinite(base_cents)||fabs(base_cents)>1200) return 0;
    if (!variation) return render(s,key,0,base_cents,1,1,0);
    double v=variation*.01;
    double cents=base_cents+200*v*random_signed(s);
    double force=1+.115*v*random_signed(s);
    double width=1+.17*v*random_signed(s);
    return render(s,key,0,cents,force,width,v);
}
