#!/usr/bin/env python3
"""Exercise parser, PNG decoding, geometry sampling, snapshots, and errors without a display."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

PROBE = Path(sys.argv[1]).resolve()
VERSION = sys.argv[2]
sys.argv = sys.argv[:1]


def png_chunk(kind, data):
    return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))


class ProbeTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        png = b'\x89PNG\r\n\x1a\n'
        png += png_chunk(b'IHDR', struct.pack('>IIBBBBB', 2, 2, 8, 6, 0, 0, 0))
        png += png_chunk(b'IDAT', zlib.compress((b'\0' + b'\xff\xff\xff\xff' * 2) * 2))
        png += png_chunk(b'IEND', b'')
        (self.root / 'page.png').write_bytes(png)
        (self.root / 'test.atlas').write_text(
            'page.png\nsize: 2,2\nformat: RGBA8888\nfilter: Linear,Linear\nrepeat: none\n'
            'pixel\n  rotate: false\n  xy: 0,0\n  size: 2,2\n  orig: 2,2\n  offset: 0,0\n  index: -1\n')
        self.model = {
            'skeleton': {'spine': VERSION + '.0'},
            'bones': [{'name': 'root'}],
            'slots': [{'name': 'slot', 'bone': 'root', 'attachment': 'pixel'}],
            'skins': [{'name': 'default', 'attachments': {'slot': {'pixel': {'width': 2, 'height': 2}}}}],
            'animations': {'move': {'bones': {'root': {'translate': [{'x': 0}, {'time': 1, 'x': 10}]}}}},
        }
        self.save_model()

    def save_model(self):
        (self.root / 'test.json').write_text(json.dumps(self.model))

    def call(self, *extra, success=True):
        result = subprocess.run([str(PROBE), str(self.root / 'test.json'),
                                 str(self.root / 'test.atlas'), *extra],
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0 if success else 1, result.stdout + result.stderr)
        return json.loads(result.stdout)

    def test_samples_whole_animation_and_serializes_a_frame(self):
        target = self.root / 'frame.json'
        result = self.call('default', 'move', '--snapshot', str(target), '--frame', '0.5')
        self.assertEqual(result['samples'], 61)
        self.assertEqual(result['minTriangles'], 2)
        self.assertEqual(result['maxTriangles'], 2)
        self.assertGreater(result['geometryChanges'], 0)
        snapshot = json.loads(target.read_text())
        command = snapshot['commands'][0]
        self.assertEqual(len(command['positions']), len(command['uvs']))
        self.assertEqual(len(command['colors']), len(command['positions']) // 2)
        self.assertEqual(command['texture'], str(self.root / 'page.png'))
        self.assertAlmostEqual(snapshot['bounds'][0], 4.0, places=4)

    def test_mesh_attachment_produces_indexed_triangles(self):
        self.model['skins'][0]['attachments']['slot']['pixel'] = {
            'type': 'mesh', 'uvs': [0, 0, 1, 0, 0.5, 1],
            'vertices': [-1, -1, 1, -1, 0, 1], 'triangles': [0, 1, 2], 'hull': 3,
        }
        self.save_model()
        result = self.call('default', 'move')
        self.assertEqual(result['minTriangles'], 1)
        self.assertEqual(result['maxTriangles'], 1)
        self.assertGreater(result['geometryChanges'], 0)

    def test_missing_json_and_atlas_are_rejected(self):
        (self.root / 'test.json').unlink()
        self.assertIn('cannot read', self.call(success=False)['error'])
        self.save_model()
        (self.root / 'test.atlas').unlink()
        self.assertIn('cannot read', self.call(success=False)['error'])

    def test_runtime_version_mismatch_is_rejected(self):
        self.model['skeleton']['spine'] = '3.8.0'
        self.save_model()
        self.assertIn('does not match runtime', self.call(success=False)['error'])

    def test_corrupt_png_is_rejected(self):
        (self.root / 'page.png').write_bytes(b'not a PNG')
        self.assertIn('PNG decode failed', self.call(success=False)['error'])

    def test_missing_atlas_image_is_rejected(self):
        (self.root / 'page.png').unlink()
        self.assertIn('PNG decode failed', self.call(success=False)['error'])

    def test_atlas_image_dimensions_are_checked(self):
        atlas = self.root / 'test.atlas'
        atlas.write_text(atlas.read_text().replace('size: 2,2', 'size: 4,4', 1))
        self.assertIn('dimensions differ', self.call(success=False)['error'])

    def test_unknown_skin_and_animation_are_rejected(self):
        self.assertIn('unknown skin', self.call('missing', success=False)['error'])
        self.assertIn('unknown animation', self.call('default', 'missing', success=False)['error'])

    def test_bad_json_and_bad_time_are_rejected(self):
        (self.root / 'test.json').write_text('{')
        self.assertIn('invalid skeleton JSON', self.call(success=False)['error'])
        self.save_model()
        self.assertIn('finite and non-negative', self.call('--frame', 'nan', success=False)['error'])
        self.assertIn('exceeds animation duration', self.call('--frame', '2', success=False)['error'])


if __name__ == '__main__':
    unittest.main()
