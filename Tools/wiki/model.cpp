// Independent model written from the wiki's formulas, compared with the engine and its feedback as shipped. Exit
// code 1 if a setting differs, or if the added sound differs by more than -85 dB (measured: -90 dB or less).
#include "../../Source/CashmereEngine.h"
#include "../../Source/Voicings.h"
#include <cstdio>
#include <random>
using namespace eburklangtx; using std::pow; using std::exp; using std::sqrt; using std::abs;
static double lpc(double f,double fs){return 1-exp(-2*kPi*f/fs);} static double tc(double t,double fs){return 1-exp(-1/(t*fs));}
struct P{double emH,emL,k,n,b,core,even,s,fe,h,w,fh;};            // effective settings
static double lerp(double a,double b,double t){return a+t*(b-a);}
// --- the wiki's mapping from knobs to settings, one colour at a time
static P settings(bool red,double knob,double drive){
  const double x=knob/30,d=drive/30; double X=x; if(red&&knob<25)X=(knob+6.6*(1-knob/25)*(1-exp(-knob/1.2)))/30;
  const double q=X-0.3*X*X*(1-X); auto&T=red?tables::cashmereRed:tables::cashmereBlue;
  double a=q*6;int i=std::min(5,(int)a);a-=i; double c=d*2;int j=std::min(1,(int)c);c-=j;
  auto get=[&](int f,bool lg){auto g=[&](int I,int J){double v=T[I][J][f];return lg?std::log(v):v;}; double v=lerp(lerp(g(i,j),g(i,j+1),c),lerp(g(i+1,j),g(i+1,j+1),c),a);return lg?exp(v):v;};
  P p{get(4,0),get(5,0),get(6,1),get(7,0),get(8,0),get(10,1),get(13,0),get(14,1),get(15,1),get(16,0),get(17,1),get(18,1)};
  const double W=std::min(1.0,2*X);
  if(red){ p.emH+=0.5*X+5*W; p.emL+=-4.5*X-6*W;
    const double S=std::min(3.0,9*X)+std::clamp(6*X-2,0.0,2.0); p.k*=pow(10,(S-2*X+2*d*X*(1-X))/20);
    p.n=lerp(p.n,std::max(1.5,1.3+X),std::min(1.0,3*X)); p.core*=1-0.9*W; p.even*=0.3*(1-W); p.h*=(1-0.2*X)*(1-0.9*W); }
  else { p.emH+=-7.5*X-10*W; p.emL+=-4.5*X+11*W; p.k*=(1-0.12*X)*pow(10,-9*X/20); p.core+=0.25*W; p.even*=1-0.5*W; p.fe*=1+4*W; p.h=p.h*(1-0.2*X)+2.5*W; }
  return p; }
struct Shelf{Biquad b;void set(double fs,double f,double g,bool h){b.setShelf(fs,f,g,h);}};
struct Model{ bool red; P p; double fs; double tol[4]; bool mem; double tH,tL;
  Biquad t1,t2,e1,e2,d1,d2; double F1=0,F2=0,T1=0,T2=0,up=0,phi=0,err=0,cc=0,psi=0,chi=0,chiP=0,chiR=0,Q=0,q0=0,m1=0,m2=0,m3=0,M=1;int dir=1; double airLp=0,airS=0;
  void init(){ t1.setShelf(fs,8000,tH,true);t2.setShelf(fs,160,tL,false);e1.setShelf(fs,2500,p.emH,true);e2.setShelf(fs,200,p.emL,false);d1.setInverseOf(e1);d2.setInverseOf(e2);}
  double K(double z){return z*pow(1+pow(abs(z),p.n),-1/p.n);} double Kd(double z){return pow(1+pow(abs(z),p.n),-1/p.n-1);}
  void block(){ if(mem){const double C=4.5*(0.65*m2+0.35*m3); M=1-0.5*C/(1+C);} }
  double air(double x,double half){ airLp+=lpc(5000,fs)*(x-airLp); const double z=airLp*airLp/(1+0.25*airLp*airLp),o=-half*(z-airS)*fs; airS=z; return o; }
  double tone(double x){return t2.process(t1.process(x));}
  double run(double u,double D,double g){ // returns output of the stage
    const double e=T1-T2; double x=u-D*e/sqrt(1+64*e*e); x=e2.process(e1.process(x));
    const double k=p.k*tol[0],b=p.b*tol[1]*M; const double c=g*Kd(b)*(F1-F2);
    auto f=[&](double z){return (K(k*(z-c)+b)-K(b))/(k*Kd(b));};
    const double m=(up+x)/2,h=(x-up)/(2*sqrt(3.0)); const double v=x-m+(f(m+h)+f(m-h))/2; up=x;
    F1+=lpc(red?1500:6500,fs)*(v-x-F1); if(!red)F2+=lpc(480,fs)*(v-x-F2);
    const double y0=d2.process(d1.process(v)); double y=y0;
    psi+=lpc(p.fe,fs)*(y0-psi); chi+=lpc(p.fh,fs)*(y0-chi);
    { const double a=lpc(20,fs),d=p.core*tol[2]; phi+=a*(y0-phi); const double E=std::tanh(d*phi)/d-phi,o=(E-(1-a)*err)/a; err=E; cc+=lpc(520*tol[2],fs)*(o-cc); y+=cc; }
    { const double z=psi*psi/(p.s*p.s); m1+=tc(z>m1?0.010:0.200,fs)*(z-m1); m2+=tc(0.250,fs)*(m1-m2); m3+=tc(0.72*tol[1],fs)*(m1-m3); }
    y+=p.even*tol[3]*M*p.s*(sqrt(psi*psi+p.s*p.s)-p.s);
    { const double dl=chi-chiP; const int nd=dl>0?1:dl<0?-1:dir; if(nd!=dir){chiR=chiP;dir=nd;q0=0;} const double t=chi-chiR,q=dir*p.w*(sqrt(p.w*p.w+t*t)-p.w); Q=Q*exp(-1/(0.18*tol[3]*fs))+(q-q0); q0=q; chiP=chi; y+=p.h*tol[3]*Q; }
    T1+=lpc(red?6000:1250,fs)*(y-y0-T1); T2+=lpc(red?700:24,fs)*(y-y0-T2); return y; } };
struct Det{double E=0,R=0;};
int main(){ juce::ScopedNoDenormals nd; const double FS=48000; const int B=480,N=200; double worstV=0,worstE=-999;
  // 1. settings
  for(int red=0;red<2;++red)for(int k=0;k<=30;++k)for(double d:{0.,7.,15.,30.}){ auto v=cashmereVoicing(red,!red,red?k/30.:0,red?0:k/30.,d/30,false); auto p=settings(red,k,d);
    const double a[]{v.emphH,v.emphL,v.drive,v.knee,v.bias,v.core,v.even,v.evenSat,v.evenFc,v.hyst,v.hystW,v.hystFc},b[]{p.emH,p.emL,p.k,p.n,p.b,p.core,p.even,p.s,p.fe,p.h,p.w,p.fh};
    for(int i=0;i<12;++i){const double q=abs(a[i]-b[i])/std::max(1e-3,abs(a[i])); if(q>worstV){worstV=q; if(q>1e-6)std::printf("setting %d red %d knob %d drive %.0f: %g vs %g\n",i,red,k,d,a[i],b[i]);}} }
  std::printf("settings: largest relative difference %.1e\n",worstV);
  // 2. the saturation stage, both colours, at 2x and 4x, tolerance on, bias memory on/off, Depth on for Red
  std::mt19937 rng(5); std::normal_distribution<double> nz(0,1);
  struct T{bool red;double knob,drive;bool mem,depth;int os;}; for(T t:{T{true,15,0,false,false,1},T{true,28,20,true,false,1},T{true,15,0,false,true,1},T{true,6,30,true,true,0},T{false,15,0,false,false,1},T{false,30,30,true,false,1},T{false,4,10,true,false,0}}){
    const double r=t.red?t.knob/30:0,b=t.red?0:t.knob/30; auto v=cashmereVoicing(t.red,!t.red,r,b,t.drive/30,false); v.depth=t.depth;
    CashmereStage st; st.residualOnly=true; st.filterRed=t.red; st.wideRedOutput=t.red; st.driveSpread=t.red?0.6:1; st.shapedFeedback=true; st.adaa=true; st.setChannelTolerance(true); st.setBiasMemory(t.mem);
    auto col=v.colour(0); st.targetLoopGain=v.feedback[t.red?0:1]; st.setVoicing(col); st.prepare(FS,B,2,t.os); st.snapToTarget();
    RedDepth dep; dep.prepare(FS,B); dep.setTarget(t.depth); dep.snap(); dep.reset();
    juce::dsp::Oversampling<float> os(2,(size_t)t.os+1,juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple,true,true); os.initProcessing(B);
    const int F=2<<t.os; const double of=FS*F; Model m[2]; const double tl[2][4]{{1.02,1.04,1.025,1.03},{.98,.96,.975,.97}};
    const double X=t.red&&t.knob<25?(t.knob+6.6*(1-t.knob/25)*(1-exp(-t.knob/1.2)))/30:t.knob/30;
    for(int c=0;c<2;++c){m[c].red=t.red;m[c].p=settings(t.red,t.knob,t.drive);m[c].fs=of;for(int j=0;j<4;++j)m[c].tol[j]=tl[c][j]; if(t.red)m[c].tol[0]=1+0.6*(tl[c][0]-1); m[c].mem=t.mem;m[c].tH=t.red?1.5*r:0;m[c].tL=t.red?0:1.5*b;m[c].init();}
    const double g=t.red?0.28-0.20*X:0.32-0.22*b; const double pts[]{.30,.27,.21,.15,.10,.05,.02}; double pp=X*6;int pi=std::min(5,(int)pp); const double rho=lerp(pts[pi],pts[pi+1],pp-pi);
    const double mixT=t.red?1:pow(10,-0.5*(1-b*b)*(1-exp(-15*b))); const double pivot=pow(10,(t.red?-30:-22)/10.);
    double E=0,R=0;
    double hp[2][2]{},en=0,lev=1,want=1,gp=1;int cnt=0; const double airS=9e-6*pow(X,1.8);
    double ph[4]{},pw=0,pe=0,sigE=0; long total=0; double lpn[2]{};
    for(int bl=0;bl<N;++bl){ juce::AudioBuffer<float> x(2,B),y(2,B); const double amp=bl%50<20?0.5:bl%50<35?0.05:0.9;
      for(int i=0;i<B;++i)for(int c=0;c<2;++c){ lpn[c]+=0.08*(nz(rng)-lpn[c]); const double tt=(bl*B+i)/FS; const double s=amp*(0.5*std::sin(2*kPi*70*tt)+0.25*std::sin(2*kPi*(c?2300:3100)*tt)+0.5*lpn[c]); x.setSample(c,i,(float)s);y.setSample(c,i,(float)s);}
      const float* xp[2]{x.getReadPointer(0),x.getReadPointer(1)}; std::vector<double> G(B+1),A(B+1); G[0]=gp;
      for(int i=0;i<B;++i){ double p=0; for(int c=0;c<2;++c){double q=xp[c][i];for(auto&s:hp[c]){s+=lpc(1500,FS)*(q-s);q-=s;}p+=q*q/2;} en+=tc(.008,FS)*(p-en); if(++cnt==8){cnt=0;const double L=10*std::log10(en+1e-20),un=-30-L;const double z=un<=-3?0:un>=3?un:(un+3)*(un+3)/12;want=pow(10,std::min(9.0,.6*z)/20);} lev+=tc(want<lev?.0015:.25,FS)*(want-lev);G[i+1]=lev;}
      gp=G[B]; const double* lift=nullptr; if(t.depth)lift=dep.process(xp,2,B);
      juce::dsp::AudioBlock<float> bx(x),by(y); auto a=st.processUp(bx,nullptr,lift,t.depth?dep.airAmounts():nullptr); auto u=os.processSamplesUp(by); const int n=(int)u.getNumSamples();
      for(int i=0;i<n;++i){ if(i%32==0)for(auto&q:m)q.block(); double in[2],gg=1; if(t.depth)gg=lerp(G[i/F],G[i/F+1],(i%F+1)/(double)F);
        for(int c=0;c<2;++c)in[c]=(float)(u.getSample(c,i)*(float)1*1.0); if(t.depth)for(auto&q:in)q=(float)(q*gg);
        E+=tc(.010,of)*((in[0]*in[0]+in[1]*in[1])/2-E); const double red=.45*E/(E+pivot); R+=tc(red>R?.020:.280,of)*(red-R); const double D=rho*(1-R);
        for(int c=0;c<2;++c){ const double w=m[c].tone(in[c]); double d=m[c].run(w,D,g)-w; if(t.depth)d=(d+m[c].air(w,airS/2))/gg; d*=mixT; const double e=a.getSample(c,i)-d; if(bl>3){pw+=d*d;pe+=e*e;sigE+=in[c]*in[c];++total;} } } }
    std::printf("%s %2.0f drive %2.0f %s%s%dx: added sound %.1f dB re input, model minus engine %.1f dB re the added sound\n",t.red?"Red ":"Blue",t.knob,t.drive,t.mem?"memory ":"",t.depth?"Depth ":"",F,10*std::log10(pw/sigE),10*std::log10(pe/pw)); worstE=std::max(worstE,10*std::log10(pe/pw)); }
  // 3. Crystal Drive
  double w=0; for(double d:{0.,15.,25.,30.}){ auto v=cashmereVoicing(false,false,0,0,d/30,true); const double T=1.3*pow(10,(10-0.4*d)/20); for(double x=-8;x<=8;x+=.01){const double C=x<0?T:.82*T; const double y=x/std::cbrt(1+pow(abs(x/C),3)); w=std::max(w,abs(y-zenerClip(x,v.zenerThr)));} }
  std::printf("Crystal Drive: largest difference %.1e\n",w);
  const bool ok=worstV<1e-9&&worstE<-85&&w<1e-9; std::puts(ok?"PASS":"FAIL"); return ok?0:1; }
