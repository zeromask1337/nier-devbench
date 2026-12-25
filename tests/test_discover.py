import json
from pathlib import Path
import re
import tempfile
import unittest

from devbench.discover import DEFAULT_SOURCE, NvrCoverageCatalog, analyze_coverage
from devbench.nvr_counters import activation_rates, collect_counters, counter_delta, parse_counters


class CoverageTest(unittest.TestCase):
    @unittest.skipUnless(DEFAULT_SOURCE.is_dir(), "NVR checkout unavailable")
    def test_complete_real_scan(self):
        catalog = NvrCoverageCatalog.scan()
        literal = set()
        for sub in ("src", "bridge/shading/src"):
            for path in (DEFAULT_SOURCE/sub).rglob("*"):
                if path.suffix in (".hpp", ".cpp", ".inc"):
                    literal.update(re.findall(r'"([a-f0-9]{64})"', path.read_text()))
        self.assertEqual(set(catalog), literal)
        self.assertGreaterEqual(len(catalog), 61)
        self.assertEqual(len(catalog.fingerprints), 535)
        self.assertEqual(len(catalog.replay_only), 2)
        for sha in catalog.replay_only:
            self.assertIsNone(catalog.match(sha))
        for sha, entry in catalog.items():
            self.assertEqual(set(entry), {"component", "file", "pass_hint", "optimization_name"})
            self.assertTrue((DEFAULT_SOURCE/entry["file"]).is_file())
            self.assertIn(sha, (DEFAULT_SOURCE/entry["file"]).read_text())
        self.assertEqual(catalog.match("a"*64, "045a9ae723a390cb")["file"], "bridge/shading/src/shaders.inc")
        self.assertEqual(catalog.match("f"*64, matcher="probe_reader")["pass_hint"], "R26")
        self.assertIn("distortion_fs", catalog.structural)
        self.assertEqual(catalog["dd5056e91c4218f5226096846b5a318fcfefa0c5483ea2ba048f08626177a93c"]["pass_hint"], "C1")
        self.assertEqual(catalog["7713bf84f7d4e1ad1cb1c6ab032c2eb5a5b3e646a728d0c31a1af98b223cd5b2"]["pass_hint"], "R32_Motion")

    def test_distinct_stage_cost_conservation_and_zone_ranking(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp)/"src"
            src.mkdir()
            (src/"material.hpp").write_text('constexpr auto id="'+"a"*64+'";')
            shading = Path(tmp)/"bridge/shading/src"
            shading.mkdir(parents=True)
            (shading/"shaders.inc").write_text("0x0123456789abcdefull,\n")
            catalog = NvrCoverageCatalog(tmp)
        known, shared, rare, local = (ch*64 for ch in "abcd")
        desert = {"shaders": [
            dict(vs_sha=known, fs_sha=shared, gpu_us=100, draws=10, pass_tag="R26"),
            dict(cs_sha=rare, gpu_us=90, dispatches=4, pass_tag="C2"),
            dict(fs_sha="f"*64, fs_fnv="0123456789abcdef", gpu_us=30, draws=2, pass_tag="R26")]}
        forest = {"shaders": [
            dict(fs_sha=shared, gpu_us=25, draws=3, pass_tag="R26"),
            dict(fs_sha=local, gpu_us=50, draws=5, pass_tag="R27")]}
        result = analyze_coverage({"Desert": desert, "Forest": [forest, forest]}, catalog)
        self.assertEqual(result["covered_shaders"], 2)
        self.assertEqual(result["uncovered_shaders"], 3)
        self.assertEqual(result["covered_gpu_us"], 80)
        self.assertEqual(result["uncovered_gpu_us"], 290)
        self.assertEqual(result["locations"]["Desert"]["uncovered_gpu_us"], 140)
        rows = result["uncovered_hotspots"]
        self.assertEqual([r["sha256"] for r in rows], [shared, local, rare])
        self.assertEqual(rows[0]["draws"], 16)
        self.assertEqual(rows[0]["zones"], ["Desert", "Forest"])
        self.assertFalse(rows[0]["zone_specific"])
        self.assertTrue(rows[0]["estimated"])
        self.assertTrue(rows[-1]["zone_specific"])
        self.assertEqual(rows[-1]["dispatches"], 4)
        self.assertEqual(result["locations"]["Desert"]["uncovered_hotspots"][0]["sha256"], rare)
        json.dumps(result, allow_nan=False)


class CountersTest(unittest.TestCase):
    def test_reports(self):
        doc = parse_counters("""
warn: unrelated frame=100 mode=3
NVR aoV3Lin4Hits=20 aoV3R16FullHits=15 aoV3Fallbacks=5 aoV3RejectMask=10
NVR bloomOpt programs=1
NVR coverage programs=5 fallback=1
NVR UI distortion programs=3 fallback=0
NVR shadow filter programs=2 draws=20 fallback=2
NVR cascade mode=3 cascadeFastDraws=70 cascadeSafe9Draws=20 cascadeBaseDraws=10 cascadeFastFallback=4 cascadeC4Draws=70 draw=2 vertices=1 depth=5
NVR cascade-strip uploads_ok=3 propagated=2 wiped_img2buf=1
NVR ao=1 r16=24/6 contourFast=1 fused=18
NVR post mode=11 r50=2/0 r14=40/0 r13=8/2
NVR volume programs=2 draws=7 fallback=1 projected_shadow_draws=10
NVR contour programs=3 draws=50 fallback=1
NVR bilateral programs=5 draws=40 fallback=1 unverified=9
NVR velocity programs=3 failures=0 effects=80 fallback=0 motionDiscard=1
NVR particles programs=3 binds=34 failures=1
NVR depth frames=3600 programs=14 failures=1 scopes=3600 binds=44000 indexed=10/20/30
NVR R26 mask 6 active.
NVR probe writers 10 readers 50 variants 6 attenuation 3 fallbacks 1.
NieR compute changed 2, fallback 1.
NieR per-pixel shading: 535 pipelines changed, 3 fallbacks.
info: NVR graph frame=3600 clearFolds=2 clearMat=3 clearDropped=4 drFast=2 joinRelHeld=60 joinRelJoined=30 joinRelDrained=30
info: NVR keep-layout hits=44 same=2 delayed=3 single=1
info: NVR frame 3600 deferred-depth=7 direct-present=10 redirected=4/5/6
info: NVR shadows=90/100 stencil-reuse=4 partial-resolves=5
""")
        values = doc["totals"]
        self.assertNotIn("mode", values)
        for key, value in dict(depthIndexed=60, depthSkinned=30, cascadeDepth=5, cascadeStripUploadsOk=3,
                cascadeStripWipedImg2buf=1, aoV3RejectMask=16, r26Mask=6, coveragePrograms=5,
                distortionPrograms=3, volumeDraws=7, shadowFilterPrograms=2, contourDraws=50,
                postR16Fallback=6, postR14Draws=40, postR50Draws=2, perPixelChanged=535,
                bilateralUnverified=9, projectedShadowDraws=10, probeReaders=50, keepLayoutHits=44,
                redirectedAccept=5, deferredDepth=7, shadowDirect=90, computeFallback=1).items():
            self.assertEqual(values[key], value, key)
        rates = activation_rates(values)
        self.assertEqual(rates["postR13"], .8)
        self.assertEqual(rates["cascadeC4"], .7)
        self.assertEqual(rates["particles"], .75)
        self.assertEqual(rates["aoV3"], .875)
        self.assertEqual(rates["joinRel"], .5)
        self.assertEqual(rates["motionDiscard"], 1.)
        self.assertEqual(doc["snapshots"][0]["counters"]["depthRigid"], 10)

    def test_snapshot_attribution_and_shutdown(self):
        with tempfile.TemporaryDirectory() as tmp:
            dxvk = Path(tmp)/"NieRAutomata_d3d11.log"
            stderr = Path(tmp)/"game.log"
            dxvk.write_text("""
info: shadowSliceFrames=600 shadowSliceSkippedDraws=200 shadowSliceC2Hits=300 shadowSliceC3Hits=150 shadowSliceR10Patches=50 shadowSliceInvalidations=5 shadowSliceRejectMask=1 shadowSliceImmMask=2
info: NVR shadowSeamlessHits=570 shadowDirect=600 frame=600
info: windQueryIssued=500 windQueryCopied=420 windIndirectUsed=400 windRejectRole=1 windRejectMask=2
info: seedOnceSkipped=500 seedOnceRejectMask=1
info: NVR seedExtHits=100 frame=600
info: NVR shadowSeamlessHits=870 shadowDirect=1200 frame=1200
info: windQueryIssued=1000 windQueryCopied=840 windIndirectUsed=650 windRejectRole=1 windRejectMask=3
info: seedOnceSkipped=650 seedOnceRejectMask=3
info: NVR seedExtHits=150 frame=1200
info: NVR shadowSeamlessHits=895 shadowDirect=1250 frame=1250
""")
            stderr.write_text("""
NVR c2CoarseMode=1 c2CoarseDispatch=1 c2CoarseReaders=20 c2CoarseDispatches=600 c2CoarseFallbacks=1
NVR c2CoarseMode=1 c2CoarseDispatch=1 c2CoarseReaders=21 c2CoarseDispatches=1200 c2CoarseFallbacks=3
NVR probe writers 99 readers 20 variants 3 attenuation 4 fallbacks 1.
""")
            doc = collect_counters(dxvk, stderr, {"Desert": (0, 600), "Flooded": (600, 1200), "Short": (700, 750)})
        self.assertEqual(doc["totals"]["shadowDirect"], 1250)
        self.assertEqual(doc["totals"]["probeWriters"], 99)
        self.assertEqual(doc["locations"]["Desert"]["activation_rates"]["shadowSlice"], .5)
        delta = doc["locations"]["Flooded"]
        self.assertEqual(delta["counters"]["seedOnceSkipped"], 150)
        self.assertEqual(delta["counters"]["seedExtHits"], 50)
        self.assertEqual(delta["counters"]["seedOnceRejectMask"], 3)
        self.assertEqual(delta["counters"]["c2CoarseMode"], 1)
        self.assertEqual(delta["counters"]["c2CoarseFallbacks"], 2)
        self.assertAlmostEqual(delta["fallback_rates"]["c2Coarse"], 2/602)
        self.assertEqual(delta["activation_rates"]["shadowSeamless"], .5)
        self.assertEqual(delta["activation_rates"]["windQuery"], .5)
        self.assertEqual(delta["sampled_frames"]["c2CoarseDispatches"], [600, 1200])
        self.assertEqual(doc["locations"]["Short"]["counters"], {})
        self.assertNotIn("probeWriters", delta["counters"])
        self.assertEqual(counter_delta({"hits": 100}, {"hits": 3}), {"hits": 3})
