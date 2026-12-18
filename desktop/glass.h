/* Device-pixel drawing. All paths honour the compositor's damage rectangle. */
static unsigned sky_hash(unsigned x) {
    x ^= x>>16; x*=0x7feb352d; x ^= x>>15; x*=0x846ca68b; return x^(x>>16);
}
static int ridge(int x,int scale,unsigned seed){
    unsigned n=x/scale;
    int a=sky_hash(n+seed)&255,b=sky_hash(n+seed+1)&255;
    return (a-128)+(b-a)*(x%scale)/scale;
}
/* Dusk over an alpine lake. Cache once at the panel's native resolution. */
static void render_wallpaper(void){
    for(int i=0;i<(int)scanout.width;i++){
        int x=i*1800/scanout.width,dx=x-1200;
        int peaks[4];
        for(int k=0;k<4;k++){
            int h=0;
            for(int s=256;s>=4;s/=2) h+=ridge(x,s,173*k+s)*s/440;
            int q=x-1190+k*48;
            peaks[k]=488+53*k-q*q/(4900+400*k)+h;
        }
        for(int j=0;j<(int)scanout.height;j++){
            int y=j*1024/scanout.height,dy=y-335;
            unsigned noise=sky_hash(i+4096*j);
            int dist=dx*dx+dy*dy;
            uint32_t c=shade(0x091436,0x4962ae,y*256/367);
            c=shade(c,0xf09aba,(y-246)*256/356);
            c=shade(c,0xffbaa0,236-dist/1270);
            c=shade(c,0xffebce,210-dist/180);
            if(y<220 && (noise&4095)==1)c=shade(c,0xffffff,145-y/2);
            c=shade(c,0xfff8e2,(66*66-dist)/2);
            const uint32_t rock[]={0x876b9c,0x494d88,0x20386a,0x0a234b};
            const uint32_t haze[]={0xffb6ae,0xc080ae,0x5466a4,0x1c4164};
            for(int k=0;k<4;k++)if(y>=peaks[k]){
                int z=y-peaks[k];
                c=shade(rock[k],haze[k],z+(130-dx*dx/1450));
            }
            if(y>=700){
                int z=y-700,r=sky_hash(j);
                int wave=ridge(x,8+z/9,r);
                int u=dx+wave*(30+z)/180;
                c=shade(0x527ec5,0x071838,z*256/315);
                c=shade(c,0xffa8aa,185-z/2-u*u/1100+wave/6);
                c=shade(c,0xffedbf,170-z/2-u*u/55+wave);
                if(y<702)c=shade(c,0xbad9ee,130);
            }
            wallpaper[(size_t)j*scanout.width+i]=shade(c,(noise&1)?0xffffff:0,noise>>30);
        }
    }
}

static int inside_round(int x,int y,int w,int h,int r){
    if(x<0 || x>=w || y<0 || y>=h)return 0;
    int a=x<r?r-x-1:x>=w-r?x-w+r:0,b=y<r?r-y-1:y>=h-r?y-h+r:0;
    return a*a+b*b<=r*r;
}
/* Draw over freshly composited pixels so repeated partial paints are stable. */
void tezz_glass(int64_t address,int64_t x,int64_t y,int64_t w,int64_t h,int64_t r,int64_t tint,int64_t alpha){
    const int64_t *clip=(const int64_t *)(uintptr_t)address;
    int left=x>clip[0]?x:clip[0],top=y>clip[1]?y:clip[1];
    for(int j=top;j<y+h && j<clip[1]+clip[3];j++){
        int v=j-y;
        for(int i=left;i<x+w && i<clip[0]+clip[2];i++){
            int u=i-x;
            if(!inside_round(u,v,w,h,r))continue;
            uint32_t *p=backbuffer+j*scanout.width+i;
            uint32_t c=shade(*p,tint,alpha);
            int edge=!inside_round(u-1,v-1,w-2,h-2,r-1);
            *p=shade(c,0xe4f7ff,edge?92-58*v/h:24-24*v/h);
        }
    }
}
/* App glyphs in a 32-unit grid shared by the desktop, title bars and dock. */
void tezz_icon(int64_t address,int64_t x,int64_t y,int64_t size,int64_t id){
    const int64_t *clip=(const int64_t *)(uintptr_t)address;
    static const uint32_t palette[]={0x2877ed,0x627095,0x162542,0xf39826,0x087ba8,0x744ed8,0x5278be,0x149dac,0x225ed0,0x136477};
    if(id<0 || id>9 || size<1 || size>64)return;
    for(int j=0;j<size;j++){
        if(y+j<clip[1] || y+j>=clip[1]+clip[3])continue;
        for(int i=0;i<size;i++){
            if(x+i<clip[0] || x+i>=clip[0]+clip[2])continue;
            int a=(2*i+1)*16/size,b=(2*j+1)*16/size;
            if(!inside_round(a,b,32,32,8))continue;
            int dx=a-16,dy=b-16,d=dx*dx+dy*dy;
            int ink=0;
            uint32_t c=shade(palette[id],0xc6faff,90-3*b);
            switch(id){
            case 0:case 6:
                ink=a>=7 && a<=24 && b>=5 && b<=26;
                if(a>=10 && a<=21 && (b==11||b==12||b==16||b==17||(a<=16&&(b==21||b==22))))ink=0;
                break;
            case 1:
                ink=(d>=42 && d<90) || d<14 || (d>=74 && d<=139 &&
                    ((dx>=-2&&dx<=2)||(dy>=-2&&dy<=2)||(dx-dy>=-3&&dx-dy<=3)||(dx+dy>=-3&&dx+dy<=3)));
                break;
            case 2: ink=(a>=7 && b>=9 && b<=22 && ((b>=15&&a+b>=28&&a+b<=31) || (b<=16&&a-b>=-3&&a-b<=0))) || (b>=20&&b<=22&&a>=16&&a<=25);break;
            case 3: ink=inside_round(a-4,b-10,24,15,3)||inside_round(a-5,b-7,10,6,2);break;
            case 4: ink=(d<=127 && (d>=86 || (dy>=-1&&dy<=1) || (dx*dx*4+dy*dy>=74&&dx*dx*4+dy*dy<=132)));break;
            case 5:case 8: ink=a>5&&a<26&&b>5&&b<26&&(a<15||a>17)&&(b<15||b>17);break;
            case 7: ink=dy>=-2&&dy<=2 && (a==8||a==9||a==15||a==16||a==22||a==23);break;
            case 9: {int t=24-b,q=t*t+dx*dx;ink=t>=0 && t>=dx && t>=-dx && (q<9||(q>=36&&q<=72)||(q>=121&&q<=169)||(q>=256&&q<=324));break;}
            }
            backbuffer[(y+j)*scanout.width+x+i]=ink?0xf5fcff:c;
        }
    }
}
