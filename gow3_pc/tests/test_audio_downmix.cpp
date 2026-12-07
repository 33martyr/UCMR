/* 7.1 to stereo fold (src/runtime_audio.c). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <assert.h>
#include <math.h>
#include "../src/runtime_audio.cpp"

uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    (void)table; (void)count; (void)name;
    return 0;
}

static int near(float a, float b) { return fabsf(a-b)<1e-3f; }

/* One float frame in SDL order (FL FR C LFE BL BR SL SR) folded to stereo. */
static void fold_one(const float in[8], float out[2]) {
    unsigned char buf[8*4];
    memcpy(buf,in,sizeof(buf));
    assert(downmix_stereo(buf,1,1)==2*4);
    memcpy(out,buf,2*4);
}

int main(void) {
    float lr[2];
    /* Front channels pass at full level (SDL kept only ~0.21 of them). */
    fold_one((const float[8]){0.5f,0,0,0,0,0,0,0},lr); assert(near(lr[0],0.5f) && near(lr[1],0));
    fold_one((const float[8]){0,0.5f,0,0,0,0,0,0},lr); assert(near(lr[0],0) && near(lr[1],0.5f));
    /* Center and surrounds at -3 dB; LFE dropped. */
    fold_one((const float[8]){0,0,0.5f,0,0,0,0,0},lr); assert(near(lr[0],0.35355f) && near(lr[1],0.35355f));
    fold_one((const float[8]){0,0,0,1,0,0,0,0},lr); assert(near(lr[0],0) && near(lr[1],0));
    fold_one((const float[8]){0,0,0,0,0.5f,0,0.5f,0},lr); assert(near(lr[0],0.70711f) && near(lr[1],0));
    /* A loud mix is clamped instead of going past full scale. */
    fold_one((const float[8]){1,-1,1,0,1,-1,1,-1},lr); assert(lr[0]==1.0f && lr[1]==-1.0f);

    /* s16 frames, several in one buffer folded in place. */
    int16_t s[2*8]={16384,0,0,0,0,0,0,0, 32767,32767,32767,0,32767,32767,32767,32767};
    assert(downmix_stereo((unsigned char *)s,2,0)==2*2*2);
    assert(s[0]==16383 && s[1]==0);
    assert(s[2]==32767 && s[3]==32767);
    puts("audio downmix ok");

    /* Ports share one playback device: closing a port never closes it, so opening the next one
       never sets the device up again (a PC refused every setup after the first: silent game). */
    SDL_SetHint(SDL_HINT_AUDIO_DRIVER,"dummy");
    assert(audio_init()==0);
    if (!sdl_audio()) {
        puts("audio ports: no dummy audio driver, skipped");
        return 0;
    }
    const int32_t probe=audio_open(1,0,0,256,48000,5);              /* main, 8 ch float */
    assert(probe>0 && ports[probe & 0xff].stream);
    assert(audio_close(probe)==0);
    const int32_t main_port=audio_open(1,0,0,1024,48000,5);
    const int32_t voice=audio_open(1,2,0,1024,48000,3);              /* voice, 1 ch float */
    assert(main_port>0 && voice>0);
    assert(ports[main_port & 0xff].stream && ports[voice & 0xff].stream);
    assert(device_opens==1 && audio_device);
    static float frames[1024*8];
    assert(audio_output(main_port,frames)==1024*8);
    assert(SDL_GetAudioStreamQueued(ports[main_port & 0xff].stream)>0);
    assert(audio_close(main_port)==0 && audio_close(voice)==0);
    assert(device_opens==1);
    puts("audio ports ok");
    return 0;
}
