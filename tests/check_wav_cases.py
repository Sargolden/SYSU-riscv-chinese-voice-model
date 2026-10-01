"""Run against compiled test_wav_io. Standard library only; no speech model needed."""
import pathlib, struct, subprocess, sys, tempfile, wave
exe = str(pathlib.Path(sys.argv[1]).resolve())
def chunk(name, data):
    return name + struct.pack('<I', len(data)) + data + (b'\0' if len(data) % 2 else b'')
fmt = struct.pack('<HHIIHH', 1, 1, 16000, 32000, 2, 16)
pcm = struct.pack('<5h', -32768, -16384, 0, 16384, 32767)
def riff(payload):
    return b'RIFF' + struct.pack('<I', len(payload) + 4) + b'WAVE' + payload
with tempfile.TemporaryDirectory(prefix='vad-wav-tests-') as d:
    root = pathlib.Path(d)
    valid = {
        'canonical': riff(chunk(b'fmt ', fmt) + chunk(b'data', pcm)),
        'odd_junk': riff(chunk(b'JUNK', b'abc') + chunk(b'fmt ', fmt) + chunk(b'LIST', b'hello') + chunk(b'data', pcm)),
        'data_before_fmt': riff(chunk(b'data', pcm) + chunk(b'fmt ', fmt)),
        'long_40s': riff(chunk(b'fmt ', fmt) + chunk(b'data', b'\0\0' * 640000)),
    }
    invalid = {
        'truncated': valid['canonical'][:-1],
        'float': riff(chunk(b'fmt ', struct.pack('<HHIIHH', 3, 1, 16000, 64000, 4, 32)) + chunk(b'data', pcm)),
        '48k': riff(chunk(b'fmt ', struct.pack('<HHIIHH', 1, 1, 48000, 96000, 2, 16)) + chunk(b'data', pcm)),
        'stereo': riff(chunk(b'fmt ', struct.pack('<HHIIHH', 1, 2, 16000, 64000, 4, 16)) + chunk(b'data', pcm)),
        'empty': riff(chunk(b'fmt ', fmt) + chunk(b'data', b'')),
        'odd_pcm': riff(chunk(b'fmt ', fmt) + chunk(b'data', b'abc')),
        'no_fmt': riff(chunk(b'data', pcm)),
        'duplicate_data': riff(chunk(b'fmt ', fmt) + chunk(b'data', pcm) + chunk(b'data', pcm)),
        'chunk_overflow': riff(chunk(b'fmt ', fmt) + b'data\xff\xff\xff\xff'),
        'short_fmt': riff(chunk(b'fmt ', b'abc') + chunk(b'data', pcm)),
    }
    for good, cases in ((True, valid), (False, invalid)):
        for name, data in cases.items():
            f = root / (name + '.wav'); f.write_bytes(data)
            r = subprocess.run([exe, 'read', str(f)], text=True, capture_output=True)
            assert (r.returncode == 0) == good, (name, r.returncode, r.stdout, r.stderr)
            if good:
                assert int(r.stdout.split()[0]) == (640000 if name == 'long_40s' else 5)
                if name != 'long_40s':
                    values = list(map(float, r.stdout.split()[1:]))
                    assert all(abs(a-b) < 1e-5 for a,b in zip(values, [-1,-.5,0,.5,32767/32768]))
    output = root / 'written.wav'
    subprocess.run([exe, 'write', str(output)], check=True)
    with wave.open(str(output)) as w:
        assert (w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()) == (1,2,16000,5)
        assert struct.unpack('<5h', w.readframes(5)) == (-32768,-16384,16384,32767,0)
    assert subprocess.run([exe, 'write', str(output)], capture_output=True).returncode == 2
print('PASS 14 WAV inputs, writer bounds/PCM conversion/nonfinite handling and overwrite protection')
