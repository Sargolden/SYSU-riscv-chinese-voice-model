import os
import sys
import subprocess
import signal
import time
import wave
import pyaudio
import shutil  # 用于文件重命名
import re # 用于清洗文本
import sherpa_onnx
from llama_cpp import Llama

# 配置类
class Config:
    # 临时文件路径
    TEMP_DIR = "temp"
    AUDIO_INPUT_FILE = os.path.join(TEMP_DIR, "audio_input_file.wav")
    WHISPER_OUTPUT_DEFAULT = AUDIO_INPUT_FILE + ".txt" 
    TEXT_ASR_RESULT = os.path.join(TEMP_DIR, "text_asr_recognized.txt")
    TEXT_LLM_RESPONSE = os.path.join(TEMP_DIR, "text_llm_response.txt")
    AUDIO_OUTPUT_FILE = os.path.join(TEMP_DIR, "temp_tts.wav")

    # ASR 配置 (Whisper.cpp 启动很快，保留命令行调用即可，也可改为 whisper python 库)
    WHISPER_BIN_PATH = "third_party/whisper.cpp/build/bin/whisper-cli"
    WHISPER_MODEL_PATH = "models/ggml-medium-q5_0.bin"
    
    # LLM 配置
    # LLAMA_BIN_PATH = "..."  <-- 弃用命令行路径，改为直接加载模型
    LLAMA_MODEL_PATH = "models/Qwen3-4B-Q8_0.gguf"
    
    # TTS 配置
    TTS_MODEL_DIR = "models/vits-melo-tts-zh_en" 

    RECORD_SECONDS = 5
    SAMPLE_RATE = 16000

    @staticmethod
    def ensure_dirs():
        if not os.path.exists(Config.TEMP_DIR):
            os.makedirs(Config.TEMP_DIR)

# 录音设置 (保持不变)
class AudioRecorder:
    def __init__(self):
        self.chunk = 1024
        self.format = pyaudio.paInt16
        self.channels = 1
        self.rate = Config.SAMPLE_RATE
        self.p = pyaudio.PyAudio()

    def record(self, filename, duration):
        print(f"[*] 正在录音 {duration} 秒...")
        try:
            stream = self.p.open(format=self.format,
                                 channels=self.channels,
                                 rate=self.rate,
                                 input=True,
                                 frames_per_buffer=self.chunk)
        except Exception as e:
            print(f"[!] 打开麦克风失败: {e}")
            return False

        frames = []
        try:
            for i in range(0, int(self.rate / self.chunk * duration)):
                data = stream.read(self.chunk)
                frames.append(data)
        except Exception as e:
            print(f"[!] 录音过程中出错: {e}")
        finally:
            stream.stop_stream()
            stream.close()

        wf = wave.open(filename, 'wb')
        wf.setnchannels(self.channels)
        wf.setsampwidth(self.p.get_sample_size(self.format))
        wf.setframerate(self.rate)
        wf.writeframes(b''.join(frames))
        wf.close()
        print("[*] 录音结束")
        return True

    def close(self):
        self.p.terminate()

# ASR部分函数 (保持不变)
class ASRHandler:
    def __init__(self, engine_path, model_path):
        self.bin_path = engine_path   
        self.model_path = model_path  

    def run_inference(self, audio_file, final_text_file):
        print("[*] ASR 正在识别...")
        if not os.path.exists(audio_file):
            print(f"[!] 找不到音频文件: {audio_file}")
            return False

        # 如果你有 python 的 whisper 库，也可以改成 python 调用，速度会更快一点
        cmd = [
            self.bin_path,
            "-m", self.model_path,
            "-f", audio_file,
            "--output-txt",    
            "--no-timestamps",
            "-l","auto"
        ]

        try:
            subprocess.run(cmd, capture_output=True, text=True, check=True)
            generated_file = audio_file + ".txt"
            
            if os.path.exists(generated_file):
                with open(generated_file, 'r', encoding='utf-8') as f:
                    content = f.read().strip()
                print(f"[*] 识别结果: {content}")
                shutil.move(generated_file, final_text_file)
                return True
            else:
                print(f"[!] 未找到 Whisper 生成的默认文件: {generated_file}")
                return False
    
        except subprocess.CalledProcessError as e:
            print(f"[!] ASR 报错: {e.stderr}")
            return False

# LLM部分函数
class LLMHandler:
    def __init__(self, model_path):
        self.model_path = model_path
        print("[*] 正在加载 LLM 模型 (这可能需要几秒钟)...")
        
        if not os.path.exists(model_path):
             raise FileNotFoundError(f"LLM模型文件未找到: {model_path}")

        try:
            # 初始化 Llama 模型
            # n_ctx: 上下文窗口大小
            # n_gpu_layers: 设置为 -1 可以将所有层加载到 GPU (如果有正确安装 GPU 版包)
            # verbose: 设置为 False 减少刷屏日志
            self.llm = Llama(
                model_path=self.model_path,
                n_ctx=4096, 
                n_gpu_layers=-1, 
                verbose=False
            )
            print("[*] LLM 模型加载成功")
        except Exception as e:
            print(f"[!] LLM 模型加载失败: {e}")
            raise e

    def generate_response(self, input_text_file, output_text_file):
        print("[*] LLM 正在思考 (Memory Resident)...")
        try:
            with open(input_text_file, 'r', encoding='utf-8') as f:
                user_input = f.read().strip()
        except FileNotFoundError:
            print("[!] 找不到输入文本文件")
            return False
            
        if not user_input:
            print("[!] 未检测到用户输入")
            return False
        
        # 构建 Prompt (Qwen 格式)
        prompt = f"<|im_start|>system\nYou are a helpful assistant.<|im_end|>\n<|im_start|>user\n{user_input}<|im_end|>\n<|im_start|>assistant\n"
        
        try:
            # 调用 Python API 生成
            # stop: 遇到这些符号立即停止，解决"不退出"的问题
            output = self.llm(
                prompt,
                max_tokens=2048,
                stop=["<|im_end|>", "<|endoftext|>"],
                echo=False, # 不包含 prompt 本身
                temperature=0.7
            )
            
            # 提取文本
            raw_response = output['choices'][0]['text']

            # 数据清洗
            clean_text = raw_response
            # 1. 去除 Qwen 的思考过程标签
            clean_text = re.sub(r'<think>.*?</think>', '', clean_text, flags=re.DOTALL)
            clean_text = re.sub(r'\[Start thinking\].*?', '', clean_text, flags=re.DOTALL)
            # 2. 去除可能残留的系统标签
            clean_text = re.sub(r'<\|im_start\|>.*?<\|im_end\|>', '', clean_text, flags=re.DOTALL)
            
            final_response = clean_text.strip()

            if not final_response:
                final_response = "抱歉，我没有想好怎么回答。"

            print(f"[*] AI 回答: {final_response}")

            # 写入文件，确保 TTS 能找到文件
            with open(output_text_file, 'w', encoding='utf-8') as f:
                f.write(final_response)
            return True

        except Exception as e:
            print(f"[!] LLM 运行出错: {e}")
            return False

# TTS部分函数 (保持之前修改后的 Python API 版本)
class TTSHandler:
    def __init__(self, model_dir):
        self.model_dir = model_dir 
        print("[*] 正在加载 TTS 模型 (Sherpa-ONNX)...")
        
        model_path = os.path.join(model_dir, "model.onnx")
        lexicon_path = os.path.join(model_dir, "lexicon.txt")
        tokens_path = os.path.join(model_dir, "tokens.txt")
        
        if not os.path.exists(model_path):
            raise FileNotFoundError(f"TTS模型文件未找到: {model_path}")

        vits_config = sherpa_onnx.OfflineTtsVitsModelConfig(
            model=model_path,
            lexicon=lexicon_path,
            tokens=tokens_path,
        )
        model_config = sherpa_onnx.OfflineTtsModelConfig(
            vits=vits_config,
            num_threads=1,
            debug=False,
            provider="cpu",
        )
        tts_config = sherpa_onnx.OfflineTtsConfig(
            model=model_config,
            max_num_sentences=1,
        )

        try:
            self.tts = sherpa_onnx.OfflineTts(tts_config)
            print("[*] TTS 模型加载成功")
        except Exception as e:
            print(f"[!] TTS 模型加载失败: {e}")
            raise e

    def synthesize(self, input_text_file, output_audio_file):
        print("[*] TTS 正在合成语音...")
        try:
            with open(input_text_file, 'r', encoding='utf-8') as f:
                text_to_speak = f.read().strip()
        except FileNotFoundError:
            return False
            
        if not text_to_speak:
            return False

        try:
            start_time = time.time()
            audio = self.tts.generate(text=text_to_speak, sid=0, speed=1.0)
            sherpa_onnx.write_wave(output_audio_file, samples=audio.samples, sample_rate=audio.sample_rate)
            
            elapsed = time.time() - start_time
            print(f"[*] 合成完毕 ({elapsed:.2f}s) -> 播放中...")
            
            subprocess.run(["aplay", "-q", output_audio_file]) 
            return True
        except Exception as e:
            print(f"[!] TTS 合成失败: {e}")
            return False

def signal_handler(sig, frame):
    print("\n[!] 检测到中断信号 (Ctrl+C)，正在退出...")
    sys.exit(0)
    
def main():
    Config.ensure_dirs()
    signal.signal(signal.SIGINT, signal_handler)
    print("中山大学集成电路学院 语音交互模型 测试 (全 Python 加速版)")
    
    try:
        # 初始化模块
        recorder = AudioRecorder()
        # ASR 依然使用 subprocess (除非你也想改用 openai-whisper 库)
        asr = ASRHandler(Config.WHISPER_BIN_PATH, Config.WHISPER_MODEL_PATH)
        
        # 修改：LLM 现在只传模型路径，不需要 binary 路径
        llm = LLMHandler(Config.LLAMA_MODEL_PATH)
        
        # TTS
        tts = TTSHandler(Config.TTS_MODEL_DIR)
        
    except Exception as e:
        print(f"[!] 系统初始化失败: {e}")
        import traceback
        traceback.print_exc()
        return

    while True:
        try:
            input("\n>>> 按回车开始录音 (Ctrl+C 退出)...")
            
            # Step 1: Record
            if not recorder.record(Config.AUDIO_INPUT_FILE, Config.RECORD_SECONDS):
                continue
            
            # Step 2: ASR
            if not asr.run_inference(Config.AUDIO_INPUT_FILE, Config.TEXT_ASR_RESULT):
                continue
                
            # Step 3: LLM
            if not llm.generate_response(Config.TEXT_ASR_RESULT, Config.TEXT_LLM_RESPONSE):
                print("[!] 跳过 TTS 因为 LLM 没有生成有效回复")
                continue
                
            # Step 4: TTS
            if not tts.synthesize(Config.TEXT_LLM_RESPONSE, Config.AUDIO_OUTPUT_FILE):
                continue
                
        except KeyboardInterrupt:
            break
        except Exception as e:
            print(f"[!] 主循环发生未知错误: {e}")
            break 

    print("程序结束，清理资源...")
    recorder.close()

if __name__ == "__main__":
    main()