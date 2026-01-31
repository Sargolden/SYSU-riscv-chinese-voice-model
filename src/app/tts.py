import soundfile as sf
import sherpa_onnx
import os

def main():
    # 模型路径
    model_dir = "./models/vits-melo-tts-zh_en"
    
    # 检查模型文件是否存在
    if not os.path.exists(model_dir):
        print("错误：找不到模型文件夹，请确认你是否成功下载")
        return

    # 配置 TTS 引擎
    offline_tts_config = sherpa_onnx.OfflineTtsConfig(
        model=sherpa_onnx.OfflineTtsModelConfig(
            vits=sherpa_onnx.OfflineTtsVitsModelConfig(
                model=f"{model_dir}/model.onnx",
                lexicon=f"{model_dir}/lexicon.txt",
                tokens=f"{model_dir}/tokens.txt",
            ),
            provider="cpu",  # 强制使用 CPU，模拟 RISC-V 环境
            num_threads=1,   # 使用单线程，模拟低功耗场景
            debug=False,
        ),
        rule_fsts="",
    )

    # 初始化
    print("正在加载模型...")
    tts = sherpa_onnx.OfflineTts(offline_tts_config)

    # 生成语音
    while(True):
        # 让用户输入文本
        text = input("\n请输入要转换的文本 (输入 'q' 或 'exit' 退出): ").strip()

        if text.lower() in ['q', 'exit']:
            print("程序已退出。")
            break

        if not text:
            print("输入不能为空，请重新输入。")
            continue

        print(f"正在生成语音: {text}")
        
        try:
            audio = tts.generate(text, sid=0, speed=1.0)

            output_file = "./tts_output/output.wav"
            sf.write(output_file, audio.samples, audio.sample_rate)
            print(f"成功！音频已保存为 {output_file}")

        except Exception as e:
            print(f"生成失败，错误原因: {e}")    

        

if __name__ == "__main__":
    main()