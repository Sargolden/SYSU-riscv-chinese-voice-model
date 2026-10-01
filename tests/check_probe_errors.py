"""Runs a probe linked with fake_vad_api, NOT real ONNX inference."""
import os, pathlib, subprocess, sys, tempfile, wave
exe = str(pathlib.Path(sys.argv[1]).resolve())
with tempfile.TemporaryDirectory(prefix='vad-probe-tests-') as d:
    root = pathlib.Path(d)
    cfg = root / 'test.ini'
    cfg.write_text('[vad]\nmodel = test-double-only.onnx\nthreads = 2\n', encoding='utf-8')
    audio = root / '40s.wav'
    with wave.open(str(audio), 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(16000)
        w.writeframes(b'\0\0' * 640000)
    args = [exe, '--config', str(cfg), str(audio)]
    clean_env = dict(os.environ); clean_env.pop('TEST_VAD_THROW', None)
    r = subprocess.run(args, capture_output=True, text=True, env=clean_env)
    assert r.returncode == 0 and 'status=ok segments=0' in r.stdout, (r.stdout, r.stderr)
    env = dict(clean_env, TEST_VAD_THROW='1')
    r = subprocess.run(args, capture_output=True, text=True, env=env)
    assert r.returncode == 2 and 'injected inference error' in r.stderr
    cfg.write_text('[vad]\nthreshold = nan\n', encoding='utf-8')
    r = subprocess.run(args, capture_output=True, text=True, env=clean_env)
    assert r.returncode == 2 and 'Invalid VAD configuration' in r.stderr
    for key, value in [('threads', '2oops'), ('threshold', '0.5oops'), ('threads', '0')]:
        cfg.write_text(f'[vad]\n{key} = {value}\n', encoding='utf-8')
        r = subprocess.run(args, capture_output=True, text=True, env=clean_env)
        assert r.returncode == 2, (key, value, r.stdout, r.stderr)
print('PASS probe 40s chunking, zero-segment success, inference exception and invalid/nan/malformed config (test double only)')
