#include "tap.h"
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <math.h>
#include <string.h>
static Tap s;
int main(int argc,char **argv) {
    tap_init(&s,315);
    for (int k=0;k<12;k++) {
        for (int j=0;j<5;j++) {
            int n=tap_original(&s,k,j);
            assert(n>0 && n<=TAP_MAX);
            if(argc>1){
                char path[1024];
                snprintf(path,sizeof path,"%s/%c%d-%d.wav",argv[1],'A'+k/3,1+k%3,j+1);
                FILE *file=fopen(path,"rb");
                assert(file);
                fseek(file,44,SEEK_SET);
                for(int i=0;i<n;i++) {
                    int lo=fgetc(file),hi=fgetc(file);
                    assert(lo>=0 && hi>=0 && (uint16_t)s.pcm[i]==lo+256*hi);
                }
                assert(fgetc(file)==EOF);
                fclose(file);
            }
        }
        for (int v=0;v<=100;v++) {
            int n=tap_play(&s,k,v,0);
            assert(n>0 && n<=TAP_MAX && fabs(s.cents)<=v*2);
            assert(!s.pcm[0] && !s.pcm[n-1]);
            int peak=0;
            for(int i=0;i<n;i++) if(abs(s.pcm[i])>peak)peak=abs(s.pcm[i]);
            assert(peak>0 && peak<16384);
        }
    }
    assert(!tap_play(&s,0,101,0) && !tap_original(&s,12,1));
    puts("12 patches, 5 originals and 101 variation settings passed");
}
