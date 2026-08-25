#pragma once

#include <string>
#include <vector>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <thread>
#include <atomic>
#include "sherpa-onnx/c-api/c-api.h"

class AudioDevice;  ///< 前向声明，避免头文件循环依赖
class FarEndRefBuffer;

// ============================================================
// TTSContext：TTS 引擎封装（同步接口，保持向后兼容）
// ============================================================

/**
 * @brief Sherpa ONNX 离线 TTS 引擎封装
 *
 * 提供同步的 load_model / synthesize 接口，供上层按需调用。
 */
class TTSContext {
public:
    TTSContext();
    ~TTSContext();

    /**
     * @brief 加载 TTS 模型
     * @param model_dir 解压后的模型文件夹路径
     * @return true 加载成功
     */
    bool load_model(const std::string& model_dir, int num_threads = 2,
                    const std::string& provider = "cpu");

    /**
     * @brief 将文本合成为音频
     * @param text 待合成文本
     * @return float32 PCM 音频数据
     */
    std::vector<float> synthesize(const std::string& text);

    /** @brief 获取 TTS 模型输出采样率（首次合成后有效） */
    int getSampleRate() const { return sample_rate_; }

    /** @brief 调试 WAV 落盘开关（默认关闭；板上写盘拖慢合成，仅排查时开） */
    void setDebugWav(bool v) { debug_wav_ = v; }

private:
    /** @brief load_model 的实际实现（由 load_model 包裹 EP 异常防护与回退） */
    bool load_model_impl(const std::string& model_dir, int num_threads,
                         const std::string& provider);

    const SherpaOnnxOfflineTts* tts = nullptr;  ///< Sherpa ONNX TTS 实例
    int sample_rate_ = 0;  ///< 模型输出采样率（首次合成后填充）
    bool debug_wav_ = false;  ///< 调试 WAV 落盘开关
};

// ============================================================
// TTSPipeline：LLM-TTS 流水线并行化
// ============================================================

/**
 * @brief LLM-TTS 流水线并行化管道
 *
 * 架构：生产者-消费者模式
 *
 *   LLM 回调 ──→ [句子队列] ──→ TTS 线程 ──→ audio_dev.queueAudio() ──→ 播放
 *
 * - LLM 回调中按标点分句，将完整句子推入句子队列（非阻塞）
 * - TTS 工作线程从队列取句子，合成后直接调用 audio_dev.queueAudio()
 * - 播放设备的环形缓冲区就是音频队列，无需额外缓冲
 *
 * 相比原始同步调用 tts.synthesize() 的优势：
 * - LLM 生成不会被 TTS 合成阻塞
 * - 第一句话合成完就开始播放，不用等 LLM 全部生成完
 */
class TTSPipeline {
public:
    TTSPipeline();
    ~TTSPipeline();

    /**
     * @brief 初始化 TTS 引擎（内部创建 TTSContext 并加载模型）
     * @param model_dir 模型目录路径
     * @return true 加载成功
     */
    bool init(const std::string& model_dir, int num_threads = 2,
              const std::string& provider = "cpu");

    /**
     * @brief 启动流水线
     * @param audio_dev 音频设备引用（TTS 线程通过它直接喂音频）
     * @param far_end_ref 远端参考缓冲（可选，为空则不开启 AEC 打断）
     *
     * 在 LLM generate_response 之前调用。
     */
    void start(AudioDevice& audio_dev, FarEndRefBuffer* far_end_ref = nullptr);

    /**
     * @brief 向流水线推入一个句子（非阻塞）
     *
     * 由 LLM on_token 回调调用。当句子缓冲区遇到标点时，
     * 将完整句子推入队列。如果队列满则阻塞等待。
     *
     * @param sentence 完整的句子（含标点）
     */
    void pushSentence(const std::string& sentence);

    /**
     * @brief 推送剩余句子并等待 TTS 线程全部处理完毕（阻塞）
     *
     * 在 LLM generate_response 返回后调用。
     * 推入 END_MARKER 并 join TTS 线程。
     */
    void finish();

    /**
     * @brief 强制停止流水线（用于打断场景）
     *
     * 停止 TTS 线程，清空队列。不等待未完成的合成。
     */
    void stop();

    /** @brief 获取 TTS 模型输出采样率（首次合成后有效） */
    int getSampleRate() const { return tts_ctx_.getSampleRate(); }

    /** @brief 调试 WAV 落盘开关（透传给 TTSContext） */
    void setDebugWav(bool v) { tts_ctx_.setDebugWav(v); }

    /**
     * @brief 设置 TTS 线程的 CPU 亲和核集（P1-a 线程分核）
     *
     * 空集表示不绑定。在 start() 之前调用；tts_worker 启动时生效。
     * 注意：TTS 的 ORT 线程池在 init 时创建，需由调用方用
     * affinity::ScopedAffinity 包住 init() 使其继承同样掩码。
     */
    void setAffinity(std::vector<int> cores) { tts_affinity_ = std::move(cores); }

private:
    TTSContext tts_ctx_;                 ///< 内部 TTS 引擎实例
    AudioDevice* audio_dev_ = nullptr;   ///< 音频设备指针，TTS 线程直接喂音频
    FarEndRefBuffer* far_end_ref_ = nullptr; ///< 远端参考缓冲，供 AEC 打断使用

    std::queue<std::string> sentence_queue_; ///< 句子队列（LLM 回调 → TTS 线程）
    std::mutex sentence_mtx_;                ///< 句子队列互斥锁
    std::condition_variable sentence_cv_;    ///< 句子队列条件变量
    static constexpr int MAX_SENTENCE_QUEUE_SIZE = 8; ///< 句子队列最大长度

    std::thread tts_thread_;             ///< TTS 工作线程
    std::atomic<bool> running_{false};   ///< 流水线运行标志
    std::vector<int> tts_affinity_;      ///< TTS 线程亲和核集（空 = 不绑定）

    static constexpr const char* END_MARKER = "__PIPELINE_END__"; ///< 结束标记

    /** @brief TTS 工作线程入口 */
    void ttsWorker();
};
