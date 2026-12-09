#!/usr/bin/env python3
# =====================================================================
#  plot.py — generate all report figures from results.csv.
#  Figures: fig_speedup, fig_efficiency (multi-size), fig_scheduling,
#           fig_layout, fig_simd.  Also prints LaTeX-ready tables.
#  Usage:  python3 plot.py [results.csv] [--cores N]
#  Dependencies: matplotlib only (CSV parsed with stdlib).
# =====================================================================
import csv, sys, os
import matplotlib; matplotlib.use("Agg")
import matplotlib.pyplot as plt

CSV = next((a for a in sys.argv[1:] if not a.startswith("-")), "results.csv")
CORES = None
if "--cores" in sys.argv: CORES = int(sys.argv[sys.argv.index("--cores")+1])

rows=[]
with open(CSV) as f:
    for r in csv.DictReader(f):
        for k in ("threads","size","targets"): r[k]=int(r[k])
        for k in ("mean_s","std_s","min_s","max_s","speedup","efficiency"): r[k]=float(r[k])
        rows.append(r)

def sel(**kw):
    out=[r for r in rows if all(str(r[k])==str(v) for k,v in kw.items())]
    return sorted(out,key=lambda r:r["threads"])

NAVY="#1f4e79"; GREEN="#2e7d32"; ORANGE="#e8873a"; TEAL="#3e92a3"; RED="#c00000"

sizes=sorted({r["size"] for r in rows if r["mode"]=="brute"})
big=max(sizes) if sizes else None

def coremark():
    if CORES: plt.axvline(CORES,color=RED,ls=":",lw=1.4,label=f"{CORES} physical cores")

# ---- Fig 1: speedup, multiple input sizes (static, SoA, SIMD) --------
plt.figure(figsize=(6,4))
colors=[NAVY,ORANGE,TEAL,GREEN]
for i,sz in enumerate(sizes):
    d=[r for r in sel(mode="brute",size=sz,layout="soa",simd="on") if r["schedule"].startswith("static")]
    if not d: continue
    th=[r["threads"] for r in d]; sp=[r["speedup"] for r in d]
    # label as 64^L
    L=round(len(str(sz)) and __import__("math").log(sz,64))
    plt.plot(th,sp,"o-",lw=2,color=colors[i%4],label=f"$64^{L}$ = {sz:,}")
if sizes:
    th=sorted({r["threads"] for r in rows})
    plt.plot(th,th,"k--",alpha=0.5,label="ideal (S = p)")
coremark()
plt.xlabel("Threads"); plt.ylabel("Speedup"); plt.title("Strong scaling — multiple input sizes")
plt.legend(fontsize=8); plt.grid(True,alpha=0.3)
if sizes: plt.xticks(sorted({r["threads"] for r in rows}))
plt.tight_layout(); plt.savefig("fig_speedup.pdf"); plt.savefig("fig_speedup.png",dpi=140); plt.close()

# ---- Fig 2: efficiency (headline size) ------------------------------
if big:
    d=[r for r in sel(mode="brute",size=big,layout="soa",simd="on") if r["schedule"].startswith("static")]
    if d:
        th=[r["threads"] for r in d]; ef=[r["efficiency"]*100 for r in d]
        plt.figure(figsize=(6,4))
        plt.plot(th,ef,"s-",lw=2,color=GREEN)
        plt.axhline(100,color="k",ls="--",alpha=0.4,label="ideal (100%)"); coremark()
        plt.ylim(0,110); plt.xlabel("Threads"); plt.ylabel("Efficiency [%]")
        plt.title("Parallel efficiency (headline size)")
        plt.legend(fontsize=8); plt.grid(True,alpha=0.3); plt.xticks(th)
        plt.tight_layout(); plt.savefig("fig_efficiency.pdf"); plt.savefig("fig_efficiency.png",dpi=140); plt.close()

# ---- Fig 3: scheduling (headline size) ------------------------------
scheds=sorted({r["schedule"] for r in rows if r["mode"]=="brute" and r["size"]==big})
if len(scheds)>=2:
    plt.figure(figsize=(6,4))
    for i,s in enumerate(scheds):
        d=sel(mode="brute",size=big,layout="soa",simd="on",schedule=s)
        if d: plt.plot([r["threads"] for r in d],[r["speedup"] for r in d],"o-",lw=2,
                       color=colors[i%4],label=s)
    coremark()
    plt.xlabel("Threads"); plt.ylabel("Speedup"); plt.title("Scheduling comparison")
    plt.legend(fontsize=8); plt.grid(True,alpha=0.3)
    plt.tight_layout(); plt.savefig("fig_scheduling.pdf"); plt.savefig("fig_scheduling.png",dpi=140); plt.close()

# ---- Fig 4: SoA vs AoS ----------------------------------------------
soa=[r for r in sel(mode="brute",size=big,layout="soa",simd="on") if r["schedule"].startswith("static")]
aos=[r for r in sel(mode="brute",size=big,layout="aos",simd="on") if r["schedule"].startswith("static")]
if soa and aos:
    plt.figure(figsize=(6,4))
    plt.plot([r["threads"] for r in soa],[r["speedup"] for r in soa],"o-",lw=2,color=NAVY,label="SoA")
    plt.plot([r["threads"] for r in aos],[r["speedup"] for r in aos],"s-",lw=2,color=ORANGE,label="AoS")
    coremark()
    plt.xlabel("Threads"); plt.ylabel("Speedup"); plt.title("Memory layout: SoA vs AoS")
    plt.legend(fontsize=8); plt.grid(True,alpha=0.3)
    plt.tight_layout(); plt.savefig("fig_layout.pdf"); plt.savefig("fig_layout.png",dpi=140); plt.close()

# ---- Fig 5: SIMD on vs off (1-thread time) --------------------------
on =[r for r in sel(mode="brute",size=big,layout="soa",simd="on")  if r["schedule"].startswith("static")]
off=[r for r in sel(mode="brute",size=big,layout="soa",simd="off") if r["schedule"].startswith("static")]
if on and off:
    plt.figure(figsize=(6,4))
    plt.plot([r["threads"] for r in on], [r["mean_s"] for r in on], "o-",lw=2,color=TEAL,label="SIMD on")
    plt.plot([r["threads"] for r in off],[r["mean_s"] for r in off],"s-",lw=2,color=ORANGE,label="SIMD off")
    plt.xlabel("Threads"); plt.ylabel("Mean time [s]"); plt.title("Vectorization: SIMD on vs off")
    plt.legend(fontsize=8); plt.grid(True,alpha=0.3)
    plt.tight_layout(); plt.savefig("fig_simd.pdf"); plt.savefig("fig_simd.png",dpi=140); plt.close()

# ---- LaTeX table for the headline size ------------------------------
if big:
    d=[r for r in sel(mode="brute",size=big,layout="soa",simd="on") if r["schedule"].startswith("static")]
    print("\n% --- headline scaling table (64^? size={}) ---".format(big))
    print("Threads & Mean[s] & Std & Min & Max & Speedup & Eff. \\\\")
    for r in d:
        print(f"{r['threads']} & {r['mean_s']:.4f} & {r['std_s']:.4f} & {r['min_s']:.4f} & "
              f"{r['max_s']:.4f} & {r['speedup']:.2f} & {r['efficiency']*100:.1f}\\% \\\\")

figs=[f for f in os.listdir(".") if f.startswith("fig_") and f.endswith(".pdf")]
print("\nFigures written:", ", ".join(sorted(figs)))
