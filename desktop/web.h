/* Single desktop thread. Script output goes to the text renderer only.
 * No host objects, network access, dynamic code, or unbounded iteration. */
#include <stdint.h>
typedef struct {const uint8_t *p,*end;} WebInput;
static int web_peek(WebInput *s){return s->p<s->end?*s->p:-1;}
static int web_space(WebInput *s){
    int c;
    while((c=web_peek(s))==' ' || c=='\t' || c=='\n' || c=='\r')s->p++;
    return c;
}
static int web_take(WebInput *s,int c){
    if(web_space(s)!=c)return 0;
    s->p++;return 1;
}
static int web_decimal(WebInput *s,int *value){
    int c=web_space(s),v=0;
    if(c<'0'||c>'9')return 0;
    do{
        if(v>(2147483647-(c-'0'))/10)return 0;
        v=v*10+(c-'0');s->p++;
        c=web_peek(s);
    }while(c>='0' && c<='9');
    *value=v;return 1;
}
int64_t tezz_web_rgb(const uint8_t *p,int64_t n){
    if(n<10||n>64)return 0;
    int hsl=(p[0]|32)=='h'&&(p[1]|32)=='s'&&(p[2]|32)=='l';
    if(!hsl && ((p[0]|32)!='r'||(p[1]|32)!='g'||(p[2]|32)!='b'))return 0;
    unsigned start=(p[3]|32)=='a'?4:3;
    if(p[start]!='(')return 0;
    WebInput s={p+start+1,p+n};
    int color=0,comma=0,hue=0,sat=0;
    for(int i=0;i<3;i++){
        int v;
        int neg=hsl && i==0 && web_take(&s,'-');
        if(!web_decimal(&s,&v))return 0;
        if(hsl && !i){
            hue=((neg?-v:v)%360+360)%360;
            if(s.end-s.p>=3 && (s.p[0]|32)=='d' && (s.p[1]|32)=='e' && (s.p[2]|32)=='g')s.p+=3;
        }else if(hsl){
            if(web_peek(&s)!='%'||v>100)return 0;
            s.p++;
            if(i==1)sat=v;
            else{
                /* Fixed point chroma and second component, scaled by 1200000. */
                int chroma=2*(v<50?v:100-v)*sat;
                int x=chroma*(hue%120<60?hue%120:120-hue%120);
                int m=(200*v-chroma)*60;
                int pure=120*chroma,mid=2*x;
                int wheel[]={pure,mid,0,0,mid,pure};
                for(int j=0;j<3;j++)
                    color=color*256+((m+wheel[(hue/60+6-2*j)%6])*255+600000)/1200000;
            }
        }else if(web_peek(&s)=='%'){
            s.p++;
            if(v>100)return 0;
            v=(v*255+50)/100;
        }
        if(!hsl && v>255)return 0;
        const uint8_t *end=s.p;
        int next=web_space(&s);
        if(i==2){
            /* The renderer has no alpha layer. Only accept fully opaque colors. */
            if(web_take(&s,comma?',':'/')){
                int alpha;
                if(!web_decimal(&s,&alpha))return 0;
                if(web_peek(&s)=='%'){s.p++;if(alpha!=100)return 0;}
                else if(alpha!=1)return 0;
            }
            if(!web_take(&s,')'))return 0;
        }else{
            if(!i)comma=next==',';
            if(comma?!web_take(&s,','):s.p==end)return 0;
        }
        if(!hsl)color=color*256+v;
    }
    return web_space(&s)==-1?color+1:0;
}

#ifndef WEB_COLOR_ONLY
typedef struct {int num;const uint8_t *str;int len;} WebValue;
typedef struct {const uint8_t *key;int len,readonly;WebValue v;} WebBinding;
typedef struct {
    WebInput in;
    WebBinding vars[24];
    int count,used;
    uint8_t pool[16384];
} WebScript;

static int web_ident(int c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||c=='_'||c=='$';}
static int web_name(WebInput *s,const uint8_t **p){
    if(!web_ident(web_space(s)))return 0;
    *p=s->p;
    int c;
    do{s->p++;c=web_peek(s);}while(web_ident(c)||(c>='0'&&c<='9'));
    return (int)(s->p-*p);
}
static int web_same(const uint8_t *a,const uint8_t *b,int n){
    for(int i=0;i<n;i++)if(a[i]!=b[i])return 0;
    return 1;
}
static int web_word(const uint8_t *p,int n,const char *s){
    for(int i=0;i<n;i++)if(!s[i]||p[i]!=(unsigned char)s[i])return 0;
    return !s[n];
}
static int web_format(WebValue v,uint8_t *dst,int space){
    if(v.str){
        if(v.len>space)return -1;
        for(int i=0;i<v.len;i++)dst[i]=v.str[i];
        return v.len;
    }
    uint8_t buf[12];int n=0;
    int64_t num=v.num;
    if(num<0)num=-num;
    do{buf[n++]='0'+num%10;num/=10;}while(num);
    if(v.num<0)buf[n++]='-';
    if(n>space)return -1;
    for(int i=0;i<n;i++)dst[i]=buf[n-1-i];
    return n;
}
static int web_append(WebScript *js,WebValue v){
    int n=web_format(v,js->pool+js->used,(int)sizeof(js->pool)-js->used);
    if(n<0)return 0;
    js->used+=n;return 1;
}
static int web_expr(WebScript *js,int depth,int min,WebValue *a){
    WebInput *s=&js->in;
    if(depth>16)return 0;
    int c=web_space(s);
    *a=(WebValue){0};
    if(c=='('){
        s->p++;
        if(!web_expr(js,depth+1,1,a)||!web_take(s,')'))return 0;
    }else if(c=='\''||c=='"'||c==96){
        s->p++;
        int start=js->used;
        for(;;){
            int b=web_peek(s);
            if(b<32||b>126||b=='<')return 0;
            s->p++;
            if(b==c)break;
            if(c==96 && b=='$' && web_peek(s)=='{'){
                s->p++;
                int at=js->used;
                WebValue inner;
                if(!web_expr(js,depth+1,1,&inner)||!web_take(s,'}'))return 0;
                /* Fold temporary expression strings back into this literal.
                   All sources are earlier bindings or start at/after at. */
                js->used=at;
                if(!web_append(js,inner))return 0;
                continue;
            }
            if(b=='\\'){
                b=web_peek(s);
                if(b=='n')b='\n';
                else if(b!='\\'&&b!='\''&&b!='"')return 0;
                s->p++;
            }
            if(js->used==(int)sizeof(js->pool))return 0;
            js->pool[js->used++]=b;
        }
        a->str=js->pool+start;a->len=js->used-start;
    }else if(web_ident(c)){
        const uint8_t *p;
        int len=web_name(s,&p),i=0;
        for(;i<js->count;i++)
            if(js->vars[i].len==len&&web_same(js->vars[i].key,p,len))break;
        if(i==js->count)return 0;
        *a=js->vars[i].v;
    }else{
        int minus=web_take(s,'-');
        if(!web_decimal(s,&a->num))return 0;
        if(minus)a->num=-a->num;
    }
    for(;;){
        c=web_space(s);
        int prec=c=='+'||c=='-'?1:c=='*'||c=='/'||c=='%'?2:0;
        if(prec<min)return 1;
        s->p++;
        WebValue b;
        if(!web_expr(js,depth+1,prec+1,&b))return 0;
        if(a->str||b.str){
            int start=js->used;
            if(c!='+'||!web_append(js,*a)||!web_append(js,b))return 0;
            a->str=js->pool+start;a->len=js->used-start;
        }else{
            int64_t x=a->num,y=b.num;
            if((c=='/'||c=='%')&&(!y||(c=='/'&&x%y)))return 0;
            int64_t r=c=='+'?x+y:c=='-'?x-y:c=='*'?x*y:c=='/'?x/y:x%y;
            if(r>2147483647||r< -2147483647)return 0;
            a->num=(int)r;
        }
    }
}
int64_t tezz_web_script(const uint8_t *p,int64_t n,uint8_t *out,int64_t cap){
    if(n<1||n>8192||cap<1||cap>4096)return -1;
    WebScript vm,*js=&vm;
    js->in=(WebInput){p,p+n};js->count=js->used=0;
    WebInput *s=&js->in;
    int used=0;
    while(web_space(s)!=-1){
        const uint8_t *key;
        int len=web_name(s,&key);
        if(!len)return -1;
        if(web_word(key,len,"const")||web_word(key,len,"let")||web_word(key,len,"var")){
            int readonly=web_word(key,len,"const");
            if(js->count>=24||!(len=web_name(s,&key))||web_word(key,len,"document")||!web_take(s,'='))return -1;
            for(int i=0;i<js->count;i++)
                if(js->vars[i].len==len&&web_same(js->vars[i].key,key,len))return -1;
            WebBinding *v=&js->vars[js->count];
            if(!web_expr(js,0,1,&v->v))return -1;
            v->key=key;v->len=len;v->readonly=readonly;js->count++;
        }else if(web_take(s,'=')){
            int i=0;
            for(;i<js->count;i++)
                if(js->vars[i].len==len && web_same(js->vars[i].key,key,len))break;
            WebValue value;
            if(i==js->count || js->vars[i].readonly || !web_expr(js,0,1,&value))return -1;
            js->vars[i].v=value;
        }else{
            if(!web_word(key,len,"document")||!web_take(s,'.'))return -1;
            len=web_name(s,&key);
            if(!len)return -1;
            int newline=web_word(key,len,"writeln");
            if((!newline&&!web_word(key,len,"write"))||!web_take(s,'('))return -1;
            do{
                WebValue v;
                if(!web_expr(js,0,1,&v))return -1;
                int amount=web_format(v,out+used,(int)cap-used);
                if(amount<0)return -1;
                used+=amount;
            }while(web_take(s,','));
            if(!web_take(s,')'))return -1;
            if(newline){
                if(used>=cap)return -1;
                out[used++]='\n';
            }
        }
        if(web_space(s)!=-1&&!web_take(s,';'))return -1;
    }
    return used;
}
#endif
