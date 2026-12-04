// What the threads that develop time-lapse frames are doing right now. When nothing finishes for a
// while the app shows which file is where (waiting for its turn at the disk, reading the file,
// decoding the RAW, developing, waiting for / running on the GPU): a file that does not come (iCloud
// not downloaded, a sleeping disk, a network folder) is then visible instead of a silent stop.
#pragma once

#include <string>

namespace astro {
namespace activity {

// a job on this thread (a frame: its file name) while the object lives
class Job {
public:
    explicit Job(const std::string& what);
    ~Job();
    Job(const Job&) = delete;
    Job& operator=(const Job&) = delete;

private:
    int id_;
    int previous_;
    unsigned previousGeneration_;
};

// the stage of this thread's job (nothing when there is none): "disk", "read", "decode", "develop",
// "gpu-wait", "gpu"
void stage(const char* name);

// the jobs in progress, one per line: what \t stage \t seconds in the stage \t seconds of the job
std::string lines();

// 中止: the jobs now in progress give up where they wait (their turn at the disk, the GPU); jobs
// started afterwards are not affected
void cancelWaiting();
// this thread's job was given up (false without a job)
bool cancelled();

}  // namespace activity
}  // namespace astro
