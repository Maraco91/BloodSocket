// Clients that stop reading, partial sends and reused descriptors, with SQPOLL.
#include "../../src/native/io_uring.c"
#include <assert.h>
// Standalone AF_UNIX test only, without TLS.
int bs_submit_allowed(int fd){return fd>=0;}

static int make_pair(uint32_t *fd){
    int pair[2];
    assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0,pair));
    *fd=pair[0];
    assert(ur_attach(pair[0])==1);
    return pair[1];
}
int main(void){
    assert(ur_init()>=4 && fixed && sqpoll);
    uint32_t fds[4]; int rx[4],small=4096;
    unsigned char src[8192], dst[8192];
    for(unsigned i=0;i<sizeof src;i++)src[i]=(unsigned char)(i*19+3);
    for(int i=0;i<4;i++)rx[i]=make_pair(&fds[i]);
    for(int i=0;i<2;i++)assert(!setsockopt(fds[i],SOL_SOCKET,SO_SNDBUF,&small,sizeof small));
    while(send(fds[0],src,sizeof src,MSG_DONTWAIT)>0){}
    assert(errno==EAGAIN);
    close(rx[2]);
    int32_t bad[2*MAX_OUT],res[4]={8192,8192,8192,8192};
    bs_begin(src,8192);
    assert(!bs_batch(fds,4,bad,2*MAX_OUT));
    assert(bs_finish(bad,2*MAX_OUT)==3);
    for(int i=0;i<3;i++)for(int j=0;j<4;j++)if((unsigned)bad[2*i]==fds[j])res[j]=bad[2*i+1];
    printf("saturated=%d short=%d closed=%d ready=%d\n",res[0],res[1],res[2],res[3]);
    assert(res[0]==0&&res[1]>0&&res[1]<8192&&res[2]<0&&res[3]==8192);
    assert(read(rx[3],dst,sizeof dst)==8192&&!memcmp(src,dst,sizeof dst));
    assert(read(rx[1],dst,sizeof dst)==res[1]);
    bs_begin(src+res[1],8192-res[1]);
    assert(!bs_batch(fds+1,1,bad,2*MAX_OUT));
    assert(!bs_finish(bad,2*MAX_OUT));
    assert(read(rx[1],dst+res[1],8192-res[1])==8192-res[1]&&!memcmp(src,dst,sizeof dst));
    for(int j=0;j<4;j++){ur_detach(fds[j]);close(fds[j]);if(j!=2)close(rx[j]);}
    uint32_t recent=0;
    for(int i=0;i<256;i++){
        int r=make_pair(fds);
        if(i)assert(recent==fds[0]);
        recent=fds[0];
        src[0]=i;
        bs_begin(src,32);
        assert(!bs_batch(fds,1,bad,2*MAX_OUT));
        assert(!bs_finish(bad,2*MAX_OUT));
        assert(read(r,dst,32)==32&&!memcmp(src,dst,32));
        ur_detach(recent); close(recent);
        assert(read(r,dst,1)==0);
        close(r);
    }
    assert(stats->attached==stats->detached&&stats->fixed_sends==261&&stats->completed==261);
    puts("OK: 261 fixed CQEs, 2 deferred, 1 disconnect, partial data restored, 256 fd reuse cycles");
}
