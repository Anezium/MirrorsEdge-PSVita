import sys
import unittest
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools/console'))
import scene_session
from session import Arm
class SceneSessionTests(unittest.TestCase):
    def spec(self):return Arm('one','scene',dict(views=1,hold=300,warmup=60))
    def log(self):
        return '\n'.join(['scene view 0 frame_ms samples 240 min 1 median 2 p99 3 max 4',
          'scene view 0 interval_ms samples 239 min 1 median 2 p99 3 max 4',
          'scene view 0 counts draws 12 batches 12 triangles 100 frame_end 300',
          'scene gpu frame 299 CPU-observed notification latency',
          'render present frame 300','scene result ok'])
    def test_complete(self):self.assertTrue(scene_session.evaluate(self.spec(),self.log(),{})['normal_exit'])
    def test_reject_missing_view(self):
        with self.assertRaises(AssertionError):scene_session.evaluate(self.spec(),self.log().replace('frame_end 300','frame_end 299'),{})
    def test_reject_missing_gpu(self):
        with self.assertRaises(AssertionError):scene_session.evaluate(self.spec(),self.log().replace('CPU-observed notification latency','unavailable'),{})
    def test_reject_incomplete_samples(self):
        with self.assertRaises(AssertionError):scene_session.evaluate(self.spec(),self.log().replace('samples 240','samples 300'),{})
    def test_reject_failed_exit(self):
        with self.assertRaises(AssertionError):scene_session.evaluate(self.spec(),self.log().replace('scene result ok','scene result failed'),{})
if __name__=='__main__':unittest.main()
