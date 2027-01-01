// More than four batches per event, including a final partial one. The
// scheduler may return completions in any order. Verify every fd by value.
#include "../../src/native/io_uring.c"
#include <assert.h>
// Standalone AF_UNIX test only, without TLS.
int bs_submit_allowed(int fd){return fd>=0;}

enum { N=1117, ROUNDS=18 };
static uint32_t fds[N];
static int receivers[N], result[N];
static void check_bad(int32_t *bad,unsigned count){
    for(unsigned j=0;j<count;j++){
        int fd=bad[j*2], status=bad[j*2+1];
        unsigned i=0;
        while(i<N&&fds[i]!=(unsigned)fd)i++;
        assert(i<N&&i%23==0&&status==-1&&result[i]==0);
        result[i]=1;
    }
}
int main(void){
    assert(ur_init()>0);
    for(int i=0;i<N;i++){
        int p[2];
        assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0,p));
        fds[i]=p[0];receivers[i]=p[1];
        assert(ur_attach(p[0])==1);
        if(i%23==0)close(p[1]);
    }
    int32_t bad[2*MAX_OUT];
    unsigned char src[127],dst[127];
    for(int round=0;round<ROUNDS;round++){
        memset(result,0,sizeof result);
        memset(src,round,sizeof src);
        assert(bs_begin(src,sizeof src));
        memset(src,0xff,sizeof src); // sender owns its bytes across FFI calls
        for(unsigned j=0;j<N;j+=depth){
            unsigned n=N-j>depth?depth:N-j;
            check_bad(bad,bs_batch(fds+j,n,bad,2*MAX_OUT));
            assert(outstanding<=limit);
        }
        check_bad(bad,bs_finish(bad,2*MAX_OUT));
        assert(outstanding==0);
        for(unsigned i=0;i<N;i++){
            if(i%23==0){assert(result[i]==1);continue;}
            assert(result[i]==0);
            assert(read(receivers[i],dst,sizeof dst)==sizeof dst);
            for(unsigned k=0;k<sizeof dst;k++)assert(dst[k]==round);
        }
    }
    assert(stats->failed+stats->full==N*ROUNDS);
    assert(stats->failed==((N+22)/23)*ROUNDS&&stats->pending==0);
    assert(stats->completed==(ringfd<0?0:N*ROUNDS));
    assert(stats->fixed_sends==(fixed?N*ROUNDS:0));
    if(window==1)assert(stats->overlap<=ROUNDS); // one partial tail per event
    if(window>1&&sqpoll)assert(stats->overlap>0);
    for(int i=0;i<N;i++){
        ur_detach(fds[i]);close(fds[i]);
        if(i%23)close(receivers[i]);
    }
    assert(stats->attached==stats->detached);
    printf("OK: %s depth=%u window=%u fixed=%d, %llu sends, %llu failures correctly matched, overlap=%llu\n",
           getenv("BS_BACKEND"),depth,window,fixed,(unsigned long long)N*ROUNDS,
           (unsigned long long)stats->failed,(unsigned long long)stats->overlap);
}
