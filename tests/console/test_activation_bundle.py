import json
from pathlib import Path
import sys
import unittest

ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tools/console'))
from session import Arm, config_text

class BundleKit(unittest.TestCase):
    def test_w1_raw_bundle_mode_matrix_and_subphase_probes(self):
        d=json.loads((ROOT/'tools/console/sessions/dy-bundle-headless.json').read_text())
        self.assertTrue(d['headless'] and d['async_load'] and d['load_bundle'])
        self.assertEqual(len(d['arms']),12)
        rows=set()
        for a in d['arms']:
            keys=dict(a['keys']);rows.add((keys['load_bundle'],keys['async_load'],keys.get('stream_probe','start')))
            self.assertIn('load_bundle '+keys['load_bundle']+'\n',config_text(Arm(a['name'],a['kind'],a),''))
        self.assertEqual(len(rows),12)
    def test_l1_startup_has_both_controls(self):
        d=json.loads((ROOT/'tools/console/sessions/dy-bundle-l1-headless.json').read_text())
        self.assertEqual(len(d['arms']),4)
        self.assertEqual(d['initial_levels'],['Chapter1_L1_P','Chapter1_L1_Doctor_Ins'])
        self.assertTrue(all(a['levels']==d['initial_levels'] for a in d['arms']))
