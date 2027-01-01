// The real shared_ring.c between processes: 4 workers write batches of random sizes and
// all read everything. Every reader must see the same bytes in the same order,
// each batch whole and uninterrupted.
#include "../../src/native/shared_ring.c"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/wait.h>
enum { WORKERS=4, BATCHES=6000 };
struct Head { uint32_t writer,batch,index,count; };
static unsigned char out[SLOTS*PAYLOAD],in[MESSAGE];
static uint32_t rnd(uint32_t *s){*s^=*s<<13;*s^=*s>>17;*s^=*s<<5;return *s;}
static size_t size(uint32_t *s){
    static const size_t edge[]={PAYLOAD-1,PAYLOAD,PAYLOAD+1,2*PAYLOAD,MESSAGE};
    uint32_t r=rnd(s)%64;
    return r<5?edge[r]:sizeof(struct Head)+rnd(s)%(r<20?3*PAYLOAD:300);
}
static uint64_t hash=14695981039346656037u;
static unsigned last[WORKERS],whole,next_index;
static struct Head open_;
static int take(void){
    size_t n=bs_next(in,sizeof in);
    if(!n)return 0;
    struct Head h;memcpy(&h,in,sizeof h);
    if(h.index==0){assert(next_index==0&&h.batch==last[h.writer]++);open_=h;}
    assert(h.writer==open_.writer&&h.batch==open_.batch&&h.index==next_index);
    for(size_t i=sizeof h;i<n;i++)assert(in[i]==(unsigned char)(h.writer*31+h.batch+h.index+i));
    next_index=h.index+1==h.count?0:h.index+1;
    if(!next_index)whole++;
    hash=(hash^(h.writer<<28^h.batch<<8^h.index^n))*1099511628211u;
    return 1;
}
int main(void){
    // Same descriptors as in the launcher, whatever this process has inherited.
    int fds[WORKERS+1],result[2],pair[2];
    for(int i=0;i<=WORKERS;i++){
        int fd=i?eventfd(0,EFD_SEMAPHORE|EFD_NONBLOCK):memfd_create("ring",0);
        assert(fd>=0&&(fds[i]=fcntl(fd,F_DUPFD,32))>=32);close(fd);
    }
    assert(!ftruncate(fds[0],SHARED_BYTES)&&!pipe(pair));
    for(int i=0;i<2;i++)assert((result[i]=fcntl(pair[i],F_DUPFD,32))>=32);
    for(int i=0;i<=WORKERS;i++)assert(dup2(fds[i],3+i)==3+i);
    setenv("BS_RING_SIZE","4",1);
    for(int w=0;w<WORKERS;w++)if(!fork()){
        char id[4];snprintf(id,sizeof id,"%d",w);setenv("BS_RING_ID",id,1);
        assert(bs_open()==4+w);
        uint32_t seed=1234567u*(w+1),ends[10],full=0;
        // Never fits, and leaves no trace.
        for(int i=0;i<10;i++)ends[i]=(i+1)*MESSAGE>SLOTS*PAYLOAD?SLOTS*PAYLOAD:(i+1)*MESSAGE;
        assert(bs_send(out,0)==-1&&bs_send(out,MESSAGE+1)==-1);
        ends[0]=5;ends[1]=5;assert(bs_send_all(out,5,ends,2)==-1);
        ends[1]=9;assert(bs_send_all(out,10,ends,2)==-1&&bs_send_all(out,10,ends,0)==-1);
        for(unsigned b=0;b<BATCHES;b++){
            unsigned count=1+rnd(&seed)%10,used=0;size_t n=0;
            for(unsigned i=0;i<count;i++){
                size_t len=size(&seed);
                if(used+slots(len)>SLOTS)len=sizeof(struct Head);
                used+=slots(len);
                struct Head h={w,b,i,count};memcpy(out+n,&h,sizeof h);
                for(size_t k=sizeof h;k<len;k++)out[n+k]=(unsigned char)(w*31+b+i+k);
                n+=len;ends[i]=(uint32_t)n;
            }
            int rc;
            while(!(rc=bs_send_all(out,n,ends,count))){full++;if(!take())sched_yield();}
            assert(rc==1);
            if(rnd(&seed)%4==0)take();
        }
        while(whole<WORKERS*BATCHES)if(!take())sched_yield();
        uint64_t r[2]={hash,full};
        assert(write(result[1],r,sizeof r)==sizeof r);
        _exit(0);
    }
    uint64_t first=0,full=0,r[2];
    for(int w=0;w<WORKERS;w++){int s;assert(wait(&s)>0&&s==0);}
    for(int w=0;w<WORKERS;w++){assert(read(result[0],r,sizeof r)==sizeof r);if(!w)first=r[0];assert(r[0]==first);full+=r[1];}
    printf("OK: %d whole batches from %d writers, same order for every reader, %s\n",WORKERS*BATCHES,WORKERS,full?"ring found full and retried":"ring never full");
}
