// ======================================================================================
// 정식판(SAN14_RELEASE, SAN14_PERF 없음) — 측정·자동 시험은 하나도 안 넣음 (2026-12-05 본인 요청)
//  perf.inc(14단계 측정·자동 시험)·health.inc(오래 돌릴 때 위험 점검)·turnprof.inc(턴 시간 나눠 보기) 대신 이 파일이 들어감.
//  부르는 자리는 그대로 두고 여기서 아무 일도 안 하는 빈 함수로 받음. 기능이 쓰는 도움 함수만 실제로 둠.
// ======================================================================================
static inline void PfPresentTick() {}
static inline void PfPresentDone(double, double) {}
static inline void PfFrameSa(const SaFrame &, float) {}
static inline void PfInit() {}
static void PfLoopDone(int64_t, int64_t) {}
static void PfBeforeLoop() {}
static void PfMapCount(ID3D11Resource *, D3D11_MAP) {}
static void PfCtxHooks() {}
