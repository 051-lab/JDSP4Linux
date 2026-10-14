import importlib.util
import math
import os
from unittest.mock import patch
from pathlib import Path
import struct
import tempfile
import unittest
spec=importlib.util.spec_from_file_location('backend_validation',Path(__file__).resolve().parents[1]/'qualify_backend.py')
backend=importlib.util.module_from_spec(spec);spec.loader.exec_module(backend)
class BackendValidationTest(unittest.TestCase):
 def signal(self,gains=(.5,.5),rate=48000):
  return b''.join(struct.pack('<ff',.125*gains[0]*math.sin(2*math.pi*440*i/rate),.0625*gains[1]*math.sin(2*math.pi*880*i/rate)) for i in range(rate//2))
 def test_actual_stereo_gain(self):
  result=backend.measure(self.signal(),48000,.5)
  self.assertEqual(result['frames'],24000)
  self.assertAlmostEqual(result['amplitudes'][0],.0625,places=5)
 def test_bad_capture_cannot_pass(self):
  for raw in [b'',b'\0'*192000,self.signal((.5,1)),struct.pack('<ff',float('nan'),0)*24000]:
   with self.subTest(bytes=len(raw)),self.assertRaises(ValueError):backend.measure(raw,48000,.5)
 def test_bypass_is_distinct(self):
  backend.measure(self.signal((1,1)),48000,1)
  with self.assertRaises(ValueError):backend.measure(self.signal((1,1)),48000,.5)
 def test_capture_requires_new_frames(self):
  with tempfile.TemporaryDirectory() as tmp:
   path=Path(tmp)/"capture.f32";path.write_bytes(self.signal())
   with self.assertRaises(ValueError):backend.capture_measurement(path,48000,.5,path.stat().st_size,timeout=.02)
   result,raw=backend.capture_measurement(path,48000,.5,0)
   self.assertEqual(result["frames"],24000)
   self.assertEqual(len(raw),192000)
 def test_inherited_backend_overrides_are_isolated(self):
  with tempfile.TemporaryDirectory() as tmp, patch.dict(os.environ, {"PIPEWIRE_RUNTIME_DIR":"/tmp/external", "PIPEWIRE_CONFIG_DIR":"/tmp/external-config", "PIPEWIRE_CONFIG_NAME":"external.conf", "PULSE_CLIENTCONFIG":"/tmp/external-pulse"}):
   session=backend.Session(Path(tmp),"pipewire")
   self.assertEqual(session.env["PIPEWIRE_RUNTIME_DIR"],str(session.private/"runtime"))
   for key in ["PIPEWIRE_CONFIG_DIR","PIPEWIRE_CONFIG_NAME","PULSE_CLIENTCONFIG"]:
    self.assertNotIn(key,session.env)
 def test_quantum_requires_effective_node_observation(self):
  top="S   ID  QUANT RATE NAME\nR 42 512 48000 jamesdsp_sink\nR 77 2048 48000 other\n"
  self.assertEqual(backend.require_quantum(top,42,512),512)
  for node,expected in [(42,2048),(99,512)]:
   with self.assertRaises(ValueError):backend.require_quantum(top,node,expected)
 def test_endpoint_must_be_owned(self):
  with tempfile.TemporaryDirectory() as tmp:
   root=Path(tmp);owned=root/'runtime';owned.mkdir();backend.require_owned(owned,root)
   with self.assertRaises(ValueError):backend.require_owned(Path('/mnt/wslg/PulseServer'),root)
   (root/'alias').symlink_to('/run/user/1000')
   with self.assertRaises(ValueError):backend.require_owned(root/'alias',root)
if __name__=='__main__':unittest.main()
