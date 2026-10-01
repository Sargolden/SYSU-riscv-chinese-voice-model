#pragma once

#include <string>
#include <vector>
#include <iostream>
#include "sherpa-onnx/c-api/c-api.h"

/**
 * @brief sherpa-onnx 流式语音识别（OnlineRecognizer）
 *
 * 基于 sherpa-onnx streaming zipformer2 模型，边录音边出字。
 * 支持两个独立的识别流（主录音流 + 打断识别流），分时复用同一 recognizer：
 * - 主录音流：RECORDING 阶段使用，VAD 端点后 finalize 得到最终文本
 * - 打断流：GENERATING / PLAYBACK 阶段使用，检测到用户打断后收集语音，
 *           转写为新一轮输入
 */
class StreamingASR {
public:
    StreamingASR();
    ~StreamingASR();

    StreamingASR(const StreamingASR&) = delete;
    StreamingASR& operator=(const StreamingASR&) = delete;

    /**
     * @brief 加载流式识别模型
     * @param model_dir 模型目录（包含 tokens.txt + encoder/decoder/joiner.onnx）
     * @return true 加载成功
     */
    bool load_model(const std::string& model_dir);

    /** @brief 是否已成功加载流式模型（未加载时 main 回退到 whisper） */
    bool isAvailable() const { return recognizer_ != nullptr; }

    // ============ 主录音流 ============

    /** @brief 开始一轮新的识别（内部创建主 stream；重复调用会先销毁旧的） */
    void beginUtterance();

    /**
     * @brief 只缓冲音频，不解码（廉价，供 IDLE 阶段使用，避免浪费 CPU）
     *
     * 与 decodeUtterance() 配合：先 accept 缓冲，进入 RECORDING 后再解码。
     * 所有已缓冲音频在 endUtterance() 时都会排空解码，不会丢失。
     */
    void acceptUtterance(const float* samples, int n);

    /** @brief 排空当前已缓冲音频的解码（RECORDING 阶段实时出字用） */
    void decodeUtterance();

    /**
     * @brief 喂入 16kHz float32 音频并解码（accept + decode）
     * @note 仅在需要实时出字的阶段使用（RECORDING / 打断收集）
     */
    void feedUtterance(const float* samples, int n);

    /** @brief 获取当前部分识别结果（实时出字用） */
    std::string getPartialText() const;

    /** @brief 识别器是否检测到端点（解码层面判定"说完了"，需先解码） */
    bool isEndpoint() const;

    /**
     * @brief 结束当前识别，返回最终文本（标记输入结束 + 排空解码）
     * @return 最终转写文本
     */
    std::string endUtterance();

    // ============ 打断识别流 ============

    /** @brief 开始打断识别流（重复调用会先销毁旧的） */
    void beginBarge();

    /**
     * @brief 只缓冲音频，不解码（GENERATING/PLAYBACK 阶段用：
     *        未打断前不需要识别结果，只留音频等打断后一次性解码）
     */
    void acceptBarge(const float* samples, int n);

    /** @brief 排空打断流当前已缓冲音频的解码（打断收集阶段用） */
    void decodeBarge();

    /** @brief 喂入 16kHz float32 音频并解码（打断流，打断收集阶段用） */
    void feedBarge(const float* samples, int n);

    /** @brief 结束打断识别流，返回最终文本 */
    std::string endBarge();

private:
    const SherpaOnnxOnlineRecognizer* recognizer_ = nullptr;  ///< 流式识别器
    const SherpaOnnxOnlineStream* main_stream_ = nullptr;     ///< 主录音流
    const SherpaOnnxOnlineStream* barge_stream_ = nullptr;    ///< 打断识别流

    /** @brief 排空解码（while ready → decode） */
    void drain(const SherpaOnnxOnlineStream* stream);
};

/**
 * @brief sherpa-onnx 离线（批式）语音识别（OfflineRecognizer）
 *
 * 基于 SenseVoice 等离线模型，VAD 端点后将整段录音一次性送识别。
 * 相比流式 ASR：精度更高（大模型）、不消耗 CPU 实时解码流、
 * 但无实时部分结果输出（需要在录音结束后等待整段解码）。
 */
class OfflineASR {
public:
    OfflineASR();
    ~OfflineASR();

    OfflineASR(const OfflineASR&) = delete;
    OfflineASR& operator=(const OfflineASR&) = delete;

    bool load_model(const std::string& model_dir, int num_threads = 2,
                    const std::string& provider = "cpu");
    bool isAvailable() const { return recognizer_ != nullptr; }

    /**
     * @brief 转写一段完整音频
     * @param samples 16kHz float32 PCM 音频数据
     * @param n       采样点数
     * @return 识别文本
     */
    std::string transcribe(const float* samples, int n);
    std::string transcribe(const std::vector<float>& audio) {
        return transcribe(audio.data(), static_cast<int>(audio.size()));
    }

private:
    const SherpaOnnxOfflineRecognizer* recognizer_ = nullptr;  ///< 离线识别器
};
