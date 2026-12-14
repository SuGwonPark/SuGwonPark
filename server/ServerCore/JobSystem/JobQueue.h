#pragma once
#include "pch.h"

using Job = std::function<void()>;

class JobQueue : public std::enable_shared_from_this<JobQueue>
{
  public:
    // 작업을 큐에 삽입 (FiFO)
    bool Push(Job job)
    {
        std::lock_guard<std::mutex> lock(lock_);
        jobs_.push_back(std::move(job));
        return !scheduled_.exchange(true);
    }

    // 게임 로직 스레드에서 주기적으로 호출하여 쌓인 Job 일괄 실행
    void Execute()
    {
        std::vector<Job> executionList;
        while (true)
        {
            {
                std::lock_guard<std::mutex> lock(lock_);
                if (jobs_.empty())
                {
                    scheduled_.store(false);
                    return;
                }
                executionList.swap(jobs_);
            }

            for (auto& job : executionList)
            {
                try
                {
                    job();
                }
                catch (const std::exception& e)
                {
                    std::cerr << "[JobQueue] 작업 예외: " << e.what() << std::endl;
                }
                catch (...)
                {
                    std::cerr << "[JobQueue] 알 수 없는 작업 예외" << std::endl;
                }
            }
            executionList.clear();
        }
    }

    void Clear()
    {
        std::lock_guard<std::mutex> lock(lock_);
        jobs_.clear();
    }

    int32_t GetJobCount()
    {
        std::lock_guard<std::mutex> lock(lock_);
        return static_cast<int32_t>(jobs_.size());
    }

  private:
    std::mutex lock_;
    std::vector<Job> jobs_;
    std::atomic<bool> scheduled_{false};
};

using JobQueueRef = std::shared_ptr<JobQueue>;