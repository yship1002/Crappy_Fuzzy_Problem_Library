#include "EDUnits_nocp.h"

#include <algorithm>
#include <cmath>
#include <vector>

// Port of scenario_model (hs=False) of EDUnits_nocp_rcf6.py: three ED units in series with recycle.
// First stage y = (rec1, cf1, rec2, cf2, rec3, cf3). Scenario s = unit s: it carries the whole network in (rec, cf)
// and every equation and bound of its own unit. The h_s term is added by the solver, not here.
// Flows are in L/s (= kg/s), concentrations in mol/m3, unit flows in the model's ND units.
namespace {

const double MN=14.0067, MW=18.01528;                    // g/mol
const double CELLS=500.0, FAR=96485.3321, RT=8.314*298.15;
const double VSALT=14*0.018/1000+53.491*0.001/1000;      // m3 moved per mol of salt
const double KD=1e-12/0.00011+1e-12/0.000105;            // salt back-diffusion, m/s
const double KW=(7.79e-11+6.29e-11)/3600*2*RT;           // osmosis, m4/(mol s)
const double RMEM=2.5e-4+1.8e-4, KCOND=149.6e-4;
const double KE=0.08147*24e-3*7*365;                     // opex1 = KE (V_blank + 500 V) I
const double CAPX=6800+2*100*(CELLS-2);
const double VNO=2*0.9*RT/FAR;                           // non-ohmic volts per ln(cC/cD)
const double SF=5.388e-6, SC=396.7;                      // flow and concentration scale factors
const double ND=500*SF*1000;                             // L/s of a whole unit per ND flow unit
const double KE2=0.08147*24e-3*CELLS*7*365;              // pumping cost factor

double conc_at(double mgl){ const double r=mgl*MW/MN/1e6; return r*1e6/(MN*r+MW); }

const double FLOW_FEED=192555.0/(1000.0*24*60*60);       // m3/s
const double N_FEED=FLOW_FEED*1366.0/MN;                 // mol/s
const double M_FEED=FLOW_FEED*1000.0*1000.0/1000.0;      // kg/s
const double C_DIL_MAX=conc_at(400), C_CONC_MIN=conc_at(30000), C_CAP=conc_at(40000);
const double N_MIN=N_FEED-C_DIL_MAX*M_FEED/1000.0;       // least N that has to reach conc3 (mol/s)
const double CUR=2*std::sqrt(CAPX*KE*(CELLS*RMEM+2.5e-5)); // cost per ampere, at the best width
const double KAPPA=CUR*FAR/(0.9*CELLS);                  // cost per mol/s of salt moved
const double M_MAX=(MN*10+MW*500)/1000;                  // kg/s

// second stage layout: NET network variables, then LOC variables of one unit
enum { ICF=0, Q=3, NIN=6, MIN=9, CIN=12, MV=15, NET=18 };
enum { I_=0, SPLIT, WID, HC, HD, QC, QD, CC, CD, LL, VV, RESC, RESD, CAPEX, OPEX1, OPEX2,
       W2, JJ, SALT, QIC, QID, AC, AD, KC, KD_, LOC };

double nlo(int t){ return t==0 ? N_FEED : N_MIN; }

std::vector<mc::Interval> networkBounds(const std::vector<mc::Interval>& y){
    std::vector<mc::Interval> b(NET);
    for (int t=0;t<3;t++){
        const mc::Interval rec=y[2*t], cf=y[2*t+1];
        b[ICF+t]=mc::Interval(1/cf.u(),1/cf.l());
        b[Q+t]=mc::Interval(std::max(0.1,rec.l()/cf.u()),std::min(1.0,rec.u()/cf.l())); // flowSplit >= 0.1, water only enters the concentrate
        b[NIN+t]=mc::Interval(nlo(t),10);
        b[MIN+t]=mc::Interval(t==0 ? M_FEED : MN*N_MIN/1000,M_MAX);
        b[CIN+t]=mc::Interval(1000*nlo(t)/M_MAX,C_CAP);
        b[MV+t]=mc::Interval(0,1);
    }
    return b;
}

std::vector<mc::Interval> unitBounds(){
    std::vector<mc::Interval> b(LOC);
    b[I_]=mc::Interval(1,200);          b[SPLIT]=mc::Interval(0.1,1);    b[WID]=mc::Interval(0.01,10);
    b[HC]=mc::Interval(0.001,0.01);     b[HD]=mc::Interval(0.001,0.01);
    b[QC]=mc::Interval(1e-3,100);       b[QD]=mc::Interval(1e-3,10);
    b[CC]=mc::Interval(1e-3*SC,100*SC); b[CD]=mc::Interval(1e-3*SC,100*SC);
    b[LL]=mc::Interval(2e-4/VNO,0.5/VNO);
    b[VV]=mc::Interval(0,5);            b[RESC]=mc::Interval(1e-6,1e-2); b[RESD]=mc::Interval(1e-6,1e-2);
    b[CAPEX]=mc::Interval(0,1e6);       b[OPEX1]=mc::Interval(0,1e6);    b[OPEX2]=mc::Interval(0,1e6);
    b[W2]=mc::Interval(1e-4,100);       b[JJ]=mc::Interval(0.01,5/RMEM);
    b[SALT]=mc::Interval(0,200*CELLS*0.9/FAR);
    b[QIC]=mc::Interval(0,M_MAX/ND);    b[QID]=mc::Interval(0,M_MAX/ND);
    b[AC]=mc::Interval(5e-4,100);       b[AD]=mc::Interval(5e-4,10);
    b[KC]=mc::Interval(0.1,1);          b[KD_]=mc::Interval(0.1,1);       // 1/(1000 h)
    return b;
}

struct Rows { // every row is g <= 0
    std::vector<mc::FFVar>& g;
    void le(const mc::FFVar& e){ g.push_back(e); }
    void eq(const mc::FFVar& e){ g.push_back(e); g.push_back(-e); }
};

// y: first stage, x: network variables (NET of them)
void addNetwork(const mc::FFVar* y,const mc::FFVar* x,Rows& r){
    for (int t=0;t<3;t++){
        const mc::FFVar &rec=y[2*t], &cf=y[2*t+1], &icf=x[ICF+t], &q=x[Q+t], &n=x[NIN+t], &M=x[MIN+t], &c=x[CIN+t], &mv=x[MV+t];
        r.eq(icf*cf-1.0);
        r.eq(q-rec*icf);
        r.eq(c*M-1000.0*n);
        r.le(cf*c-C_CAP);
        r.eq(mv*(1.0-VSALT*c)-n*rec*(1.0-icf));
        // stream bounds of the original model (N in [1e-5, 10], W in [1e-5, 500])
        for (int out=0;out<2;out++){
            const mc::FFVar share_n= out==0 ? rec : 1.0-rec;
            const mc::FFVar share_m= out==0 ? q : 1.0-q;
            r.le(1e-5-n*share_n);
            r.le(M*share_m-MN*n*share_n/1000.0-MW*500/1000);
        }
        r.le(M-MN*n/1000.0-MW*500/1000); // inlet water <= 500
    }
    for (int k=0;k<2;k++){ // x1 = feed + (1-s2) x2, x2 = s1 x1 + (1-s3) x3, x3 = s2 x2
        const int base= k==0 ? NIN : MIN;
        const double feed= k==0 ? N_FEED : M_FEED;
        const mc::FFVar s1= k==0 ? y[0] : x[Q+0], s2= k==0 ? y[2] : x[Q+1], s3= k==0 ? y[4] : x[Q+2];
        r.eq(x[base+0]-feed-(1.0-s2)*x[base+1]);
        r.eq(x[base+1]-s1*x[base+0]-(1.0-s3)*x[base+2]);
        r.eq(x[base+2]-s2*x[base+1]);
    }
    r.le(x[CIN+0]*(1.0-y[0])-C_DIL_MAX*(1.0-x[Q+0]));   // purity of dil1
    r.le(C_CONC_MIN-y[5]*x[CIN+2]);                       // purity of conc3
}

// unit t: u = its LOC variables; returns its cost
mc::FFVar addUnit(int t,const mc::FFVar* y,const mc::FFVar* x,const mc::FFVar* u,Rows& r){
    const mc::FFVar &rec=y[2*t], &cf=y[2*t+1], &q=x[Q+t], &n=x[NIN+t], &M=x[MIN+t], &c=x[CIN+t];
    const mc::FFVar &I=u[I_], &split=u[SPLIT], &w=u[WID], &hc=u[HC], &hd=u[HD], &Qc=u[QC], &Qd=u[QD], &cc=u[CC], &cd=u[CD],
        &L=u[LL], &V=u[VV], &resc=u[RESC], &resd=u[RESD], &capex=u[CAPEX], &opex1=u[OPEX1], &opex2=u[OPEX2],
        &w2=u[W2], &J=u[JJ], &salt=u[SALT], &qic=u[QIC], &qid=u[QID], &ac=u[AC], &ad=u[AD], &kc=u[KC], &kd=u[KD_];
    const mc::FFVar avg_c=(cc+c)/2.0, avg_d=(cd+c)/2.0, dC=(cc-cd)/2.0;
    // outlets in terms of y
    r.eq(cc-cf*c);
    r.eq(cd*(1.0-q)-c*(1.0-rec));
    r.eq(Qc*ND-q*M);
    r.eq(Qd*ND-(1.0-q)*M);
    // flows into the channels
    r.eq(qic*ND-split*M);
    r.eq(qid*ND-(M-split*M));
    // component and volume balances (the dilute ones follow from these)
    r.eq(w2-pow(w,2));
    r.eq(salt-CELLS*0.9/FAR*I+CELLS*KD*dC*w2);
    r.eq(salt-n*rec+split*n);
    r.eq(Qc*ND-qic*ND-1000*VSALT*salt-1000*CELLS*KW*dC*w2);
    // resistances, voltage, costs (small equations are multiplied up: the solver tolerances are 1e-4)
    r.eq(1000.0*(resc*KCOND*avg_c-hc));
    r.eq(1000.0*(resd*KCOND*avg_d-hd));
    r.eq(avg_c-avg_d*exp(L));
    r.eq(J*w2-I);
    r.eq(V-VNO*L-(resc+resd+RMEM)*J);
    r.eq(capex-CAPX*w2);
    r.eq(opex1-KE*(2.5e-5*J+CELLS*V)*I);
    // pumping cost
    r.eq(ac-(Qc+qic)/2.0);
    r.eq(ad-(Qd+qid)/2.0);
    r.eq(kc*hc*1000.0-1.0);
    r.eq(kd*hd*1000.0-1.0);
    r.eq(opex2-KE2*1e9*(0.175*SF*SF*pow(ac,2)*pow(kc,3)
                        +26125*std::pow(2e6,-0.37)*std::pow(SF,2.63)*exp(2.63*log(ad)-0.63*log(w))*pow(kd,3)));
    // implied by the equations above (nothing is cut off)
    const mc::FFVar volt=KE*CELLS*VNO*L*I;
    r.le(x[MV+t]-salt);
    r.le(CUR*I+volt-capex-opex1-opex2);
    r.le(KAPPA*salt+volt-capex-opex1-opex2);
    // the objective must be a new DAG node: generateLP takes the LAST relaxation variable as the objective, so the
    // sum capex+opex1+opex2 must not appear in any row
    return capex+opex1+opex2;
}

} // namespace

EDUnits_nocp::EDUnits_nocp(BranchingStrategy branchingStrategy) : STModel() {
    this->branching_strategy = branchingStrategy;
    this->scenario_names = {ScenarioNames::SCENARIO1, ScenarioNames::SCENARIO2, ScenarioNames::SCENARIO3};
    this->scenario_name = ScenarioNames::SCENARIO1;
    this->probability = 1.0;

    // root box of (rec, cf): the bounds of const_model, tightened by flowSplit >= 0.1
    const double n_min_balance=N_MIN; // same number as const_model's n_min
    this->first_stage_IX = {
        mc::Interval(std::max(n_min_balance/N_FEED,0.1),1), mc::Interval(1,10), // rec1, cf1
        mc::Interval(std::max(n_min_balance/10,0.1),1),     mc::Interval(1,10), // rec2, cf2
        mc::Interval(std::max(n_min_balance/10,0.1),1),     mc::Interval(1,10)  // rec3, cf3
    };
    this->second_stage_IX=networkBounds(this->first_stage_IX);
    const std::vector<mc::Interval> unit=unitBounds();
    this->second_stage_IX.insert(this->second_stage_IX.end(),unit.begin(),unit.end());
}

void EDUnits_nocp::buildDAG() {
    const auto name=this->scenario_name;
    const int t=static_cast<int>(name);
    const int n1=static_cast<int>(this->first_stage_IX.size()), n2=static_cast<int>(this->second_stage_IX.size());

    // tighten the icf and q bounds to this (rec, cf) box (implied by their equations)
    const std::vector<mc::Interval> implied=networkBounds(this->first_stage_IX);
    for (int k=ICF;k<Q+3;k++){
        const double lo=std::max(this->second_stage_IX[k].l(),implied[k].l()), up=std::min(this->second_stage_IX[k].u(),implied[k].u());
        if (lo<=up) this->second_stage_IX[k]=mc::Interval(lo,up);
    }

    this->X[name].resize(n1+n2);
    for (auto& v : this->X[name]) v.set(&this->DAG[name]);
    const mc::FFVar* y=this->X[name].data();
    const mc::FFVar* x=y+n1;

    std::vector<mc::FFVar> g;
    Rows rows{g};
    addNetwork(y,x,rows);
    const mc::FFVar cost=addUnit(t,y,x,x+NET,rows);

    std::vector<mc::FFVar> functions{this->probability*cost};
    functions.insert(functions.end(),g.begin(),g.end());
    this->F[name]=functions;
}

// centralized model (after convertToCentralizedModel): the network of copy 0 and the unit variables of copy t
void EDUnits_nocp::buildFullModelDAG() {
    const auto name=ScenarioNames::SCENARIO1;
    const int n1=static_cast<int>(this->first_stage_IX.size()), n2=static_cast<int>(this->second_stage_IX.size());
    const int per_copy=n2/static_cast<int>(this->scenario_names.size());

    this->X[name].resize(n1+n2);
    for (auto& v : this->X[name]) v.set(&this->DAG[name]);
    const mc::FFVar* y=this->X[name].data();
    const mc::FFVar* x=y+n1;

    std::vector<mc::FFVar> g;
    Rows rows{g};
    addNetwork(y,x,rows);
    mc::FFVar objective=0.0;
    for (int t=0;t<3;t++) objective+=this->probability*addUnit(t,y,x,x+t*per_copy+NET,rows);

    std::vector<mc::FFVar> functions{objective};
    functions.insert(functions.end(),g.begin(),g.end());
    this->F[name]=functions;
}

Ipopt::SmartPtr<STModel> EDUnits_nocp::clone() {
    Ipopt::SmartPtr<EDUnits_nocp> copy = new EDUnits_nocp();
    copy->scale_ = this->scale_;
    copy->scenario_name = this->scenario_name;
    copy->first_stage_IX = this->first_stage_IX;
    copy->second_stage_IX = this->second_stage_IX;
    copy->scenario_names = this->scenario_names;
    copy->probability = this->probability;
    copy->clearDAG();
    if (this->full_model_built) {
        copy->buildFullModelDAG();
    } else {
        copy->buildDAG();
    }
    return copy;
}

// try updated bound information