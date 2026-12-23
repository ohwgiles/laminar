///
/// Copyright 2019-2022 Oliver Giles
///
/// This file is part of Laminar
///
/// Laminar is free software: you can redistribute it and/or modify
/// it under the terms of the GNU General Public License as published by
/// the Free Software Foundation, either version 3 of the License, or
/// (at your option) any later version.
///
/// Laminar is distributed in the hope that it will be useful,
/// but WITHOUT ANY WARRANTY; without even the implied warranty of
/// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
/// GNU General Public License for more details.
///
/// You should have received a copy of the GNU General Public License
/// along with Laminar.  If not, see <http://www.gnu.org/licenses/>
///
#include <capnp/common.h>
#include <kj/async-unix.h>
#include "laminar-fixture.h"
#include "conf.h"
#include "http.h"

// TODO: consider handling this differently
kj::AsyncIoContext* LaminarFixture::ioContext;

TEST_F(LaminarFixture, EmptyStatusMessageStructure) {
    auto es = eventSource("/");
    ioContext->waitScope.poll();
    ASSERT_EQ(1, es->messages().size());

    auto json = es->messages().front().GetObject();
    EXPECT_STREQ("status", json["type"].GetString());
    EXPECT_STREQ("Laminar", json["title"].GetString());
    EXPECT_LT(time(nullptr) - json["time"].GetInt64(), 1);

    auto data = json["data"].GetObject();
    EXPECT_TRUE(data.HasMember("recent"));
    EXPECT_TRUE(data.HasMember("running"));
    EXPECT_TRUE(data.HasMember("queued"));
    EXPECT_TRUE(data.HasMember("executorsTotal"));
    EXPECT_TRUE(data.HasMember("executorsBusy"));
    EXPECT_TRUE(data.HasMember("buildsPerDay"));
    EXPECT_TRUE(data.HasMember("buildsPerJob"));
    EXPECT_TRUE(data.HasMember("timePerJob"));
    EXPECT_TRUE(data.HasMember("resultChanged"));
    EXPECT_TRUE(data.HasMember("lowPassRates"));
    EXPECT_TRUE(data.HasMember("buildTimeChanges"));
}

TEST_F(LaminarFixture, JobNotifyHomePage) {
    defineJob("foo", "true");
    auto es = eventSource("/");

    runJob("foo");

    ASSERT_EQ(4, es->messages().size());

    auto job_queued = es->messages().at(1).GetObject();
    EXPECT_STREQ("job_queued", job_queued["type"].GetString());
    EXPECT_STREQ("foo", job_queued["data"]["name"].GetString());

    auto job_started = es->messages().at(2).GetObject();
    EXPECT_STREQ("job_started", job_started["type"].GetString());
    EXPECT_STREQ("foo", job_started["data"]["name"].GetString());

    auto job_completed = es->messages().at(3).GetObject();
    EXPECT_STREQ("job_completed", job_completed["type"].GetString());
    EXPECT_STREQ("foo", job_completed["data"]["name"].GetString());
}

TEST_F(LaminarFixture, OnlyRelevantNotifications) {
    defineJob("job1", "true");
    defineJob("job2", "true");

    auto esHome = eventSource("/");
    auto esJobs = eventSource("/jobs");
    auto es1Job = eventSource("/jobs/job1");
    auto es2Job = eventSource("/jobs/job2");
    auto es1Run = eventSource("/jobs/job1/1");
    auto es2Run = eventSource("/jobs/job2/1");

    runJob("job1");
    runJob("job2");

    EXPECT_EQ(7, esHome->messages().size());
    EXPECT_EQ(7, esJobs->messages().size());

    EXPECT_EQ(4, es1Job->messages().size());
    EXPECT_EQ(4, es2Job->messages().size());

    EXPECT_EQ(4, es1Run->messages().size());
    EXPECT_EQ(4, es2Run->messages().size());
}

TEST_F(LaminarFixture, FailedStatus) {
    defineJob("job1", "false");
    auto run = runJob("job1");
    ASSERT_EQ(LaminarCi::JobResult::FAILED, run.result);
}

TEST_F(LaminarFixture, WorkingDirectory) {
    defineJob("job1", "pwd");
    auto run = runJob("job1");
    ASSERT_EQ(LaminarCi::JobResult::SUCCESS, run.result);
    std::string cwd{tmp.path.append(kj::Path{"run","job1","1"}).toString(true).cStr()};
    EXPECT_EQ(cwd + "\n", stripLaminarLogLines(run.log).cStr());
}


TEST_F(LaminarFixture, Environment) {
    defineJob("foo", "env");
    auto run = runJob("foo");

    std::string ws{tmp.path.append(kj::Path{"run","foo","workspace"}).toString(true).cStr()};
    std::string archive{tmp.path.append(kj::Path{"archive","foo","1"}).toString(true).cStr()};

    StringMap map = parseFromString(run.log);
    EXPECT_EQ("1", map["RUN"]);
    EXPECT_EQ("foo", map["JOB"]);
    EXPECT_EQ("success", map["RESULT"]);
    EXPECT_EQ("unknown", map["LAST_RESULT"]);
    EXPECT_EQ(ws, map["WORKSPACE"]);
    EXPECT_EQ(archive, map["ARCHIVE"]);
}

TEST_F(LaminarFixture, ParamsToEnv) {
    defineJob("foo", "env");
    StringMap params;
    params["foo"] = "bar";
    auto run = runJob("foo", params);
    StringMap map = parseFromString(run.log);
    EXPECT_EQ("bar", map["foo"]);
}

TEST_F(LaminarFixture, Abort) {
    defineJob("job1", "sleep inf");
    auto req = client().runRequest();
    req.setJobName("job1");
    auto res = req.send();
    // There isn't a nice way of knowing when the leader process is ready to
    // handle SIGTERM. Just wait until it prints something to the log
    ioContext->waitScope.poll();
    kj::HttpHeaderTable headerTable;
    char _;
    kj::newHttpClient(ioContext->lowLevelProvider->getTimer(), headerTable,
                      *ioContext->provider->getNetwork().parseAddress(bind_http.c_str()).wait(ioContext->waitScope))
            ->request(kj::HttpMethod::GET, "/log/job1/1", kj::HttpHeaders(headerTable)).response.wait(ioContext->waitScope).body
            ->tryRead(&_, 1, 1).wait(ioContext->waitScope);
    // now it should be ready to abort
    ASSERT_TRUE(laminar->abort("job1", 1));
    EXPECT_EQ(LaminarCi::JobResult::ABORTED, res.wait(ioContext->waitScope).getResult());
}

TEST_F(LaminarFixture, JobDescription) {
    defineJob("foo", "true", "DESCRIPTION=bar");
    auto es = eventSource("/jobs/foo");
    ioContext->waitScope.poll();
    ASSERT_EQ(1, es->messages().size());
    auto json = es->messages().front().GetObject();
    ASSERT_TRUE(json.HasMember("data"));
    auto data = json["data"].GetObject();
    ASSERT_TRUE(data.HasMember("description"));
    EXPECT_STREQ("bar", data["description"].GetString());
}

TEST_F(LaminarFixture, JobPagesWithoutRuns) {
    defineJob("foo", "true");
    auto es = eventSource("/jobs/foo");
    ioContext->waitScope.poll();
    ASSERT_EQ(1, es->messages().size());
    auto json = es->messages().front().GetObject();
    ASSERT_TRUE(json.HasMember("data"));
    auto data = json["data"].GetObject();
    ASSERT_TRUE(data.HasMember("pages"));
    EXPECT_EQ(1, data["pages"].GetInt());
}

TEST_F(LaminarFixture, RunHistory) {
    // succeeds on the first run only, and logs the previous result
    defineJob("foo", "echo last=$LAST_RESULT; test $RUN = 1");
    defineJob("once", "true");

    auto esFirst = eventSource("/jobs/foo");
    EXPECT_STREQ("last=unknown\n", stripLaminarLogLines(runJob("foo").log).cStr());
    EXPECT_FALSE(esFirst->messages().at(2)["data"].HasMember("etc"));
    EXPECT_STREQ("last=success\n", stripLaminarLogLines(runJob("foo").log).cStr());
    EXPECT_STREQ("last=failed\n", stripLaminarLogLines(runJob("foo").log).cStr());
    runJob("once");

    auto esHome = eventSource("/");
    auto esJobs = eventSource("/jobs");
    auto esJob = eventSource("/jobs/foo");
    auto esRun = eventSource("/jobs/foo/1");
    ioContext->waitScope.poll();

    auto home = esHome->messages().front()["data"].GetObject();
    ASSERT_EQ(1, home["resultChanged"].Size());
    EXPECT_STREQ("foo", home["resultChanged"][0]["name"].GetString());
    EXPECT_EQ(1, home["resultChanged"][0]["lastSuccess"].GetInt());
    EXPECT_EQ(3, home["resultChanged"][0]["lastFailure"].GetInt());
    ASSERT_EQ(2, home["lowPassRates"].Size());
    EXPECT_STREQ("foo", home["lowPassRates"][0]["name"].GetString());
    EXPECT_NEAR(1.0/3, home["lowPassRates"][0]["passRate"].GetDouble(), 1e-6);
    ASSERT_EQ(2, home["buildTimeChanges"].Size());
    EXPECT_STREQ("foo", home["buildTimeChanges"][0]["name"].GetString());
    ASSERT_EQ(3, home["buildTimeChanges"][0]["numbers"].Size());
    EXPECT_EQ(3, home["buildTimeChanges"][0]["numbers"][0].GetInt());
    EXPECT_EQ(3, home["buildTimeChanges"][0]["durations"].Size());

    auto jobs = esJobs->messages().front()["data"]["jobs"].GetArray();
    ASSERT_EQ(2, jobs.Size());
    EXPECT_STREQ("foo", jobs[0]["name"].GetString());
    EXPECT_EQ(3, jobs[0]["number"].GetInt());
    EXPECT_STREQ("failed", jobs[0]["result"].GetString());

    auto recent = esJob->messages().front()["data"]["recent"].GetArray();
    ASSERT_EQ(3, recent.Size());
    EXPECT_EQ(3, recent[0]["number"].GetInt());

    auto run = esRun->messages().front()["data"].GetObject();
    EXPECT_STREQ("success", run["result"].GetString());
    EXPECT_TRUE(run.HasMember("etc"));
}

TEST_F(LaminarFixture, QueueFront) {
    setNumExecutors(0);
    defineJob("foo", "true");
    defineJob("bar", "true");
    auto es = eventSource("/");
    auto req1 = client().queueRequest();
    req1.setJobName("foo");
    auto res1 = req1.send();
    auto req2 = client().queueRequest();
    req2.setFrontOfQueue(true);
    req2.setJobName("bar");
    auto res2 = req2.send();
    ioContext->waitScope.poll();
    setNumExecutors(2);
    ioContext->waitScope.poll();
    ASSERT_GE(es->messages().size(), 5);
    auto started1 = es->messages().at(3).GetObject();
    EXPECT_STREQ("job_started", started1["type"].GetString());
    EXPECT_STREQ("bar", started1["data"]["name"].GetString());
    auto started2 = es->messages().at(4).GetObject();
    EXPECT_STREQ("job_started", started2["type"].GetString());
    EXPECT_STREQ("foo", started2["data"]["name"].GetString());
}

// An output stream which can hold its first write, simulating an SSE client
// which has not yet accepted the initial status message
class BlockedOutputStream final : public kj::AsyncOutputStream {
public:
    kj::Promise<void> write(const void* buffer, size_t size) override {
        written.append(static_cast<const char*>(buffer), size);
        if(holdFirstWrite) {
            holdFirstWrite = false;
            auto paf = kj::newPromiseAndFulfiller<void>();
            release = kj::mv(paf.fulfiller);
            return kj::mv(paf.promise);
        }
        return kj::READY_NOW;
    }

    kj::Promise<void> write(kj::ArrayPtr<const kj::ArrayPtr<const kj::byte>> pieces) override {
        for(auto piece : pieces)
            written.append(reinterpret_cast<const char*>(piece.begin()), piece.size());
        return kj::READY_NOW;
    }

#if CAPNP_VERSION >= 8000 // not part of kj::AsyncOutputStream before 0.8.0
    kj::Promise<void> whenWriteDisconnected() override {
        return kj::NEVER_DONE;
    }
#endif

    std::string written;
    bool holdFirstWrite = false;
    kj::Own<kj::PromiseFulfiller<void>> release;
};

class FakeResponse final : public kj::HttpService::Response {
public:
    kj::Own<kj::AsyncOutputStream> send(uint statusCode, kj::StringPtr statusText,
            const kj::HttpHeaders& headers, kj::Maybe<uint64_t> expectedBodySize) override {
        return kj::mv(stream);
    }
    kj::Own<kj::WebSocket> acceptWebSocket(const kj::HttpHeaders& headers) override {
        kj::throwFatalException(KJ_EXCEPTION(FAILED, "not a websocket request"));
    }
    kj::Own<BlockedOutputStream> stream = kj::heap<BlockedOutputStream>();
};

class EmptyRequestStream final : public kj::AsyncInputStream {
public:
    kj::Promise<size_t> tryRead(void*, size_t, size_t) override {
        return size_t(0);
    }
};

class HttpTest {
public:
    static const kj::HttpHeaderTable& headerTable(Http& http) {
        return *http.headerTable;
    }
};

TEST_F(LaminarFixture, NotifyEventBeforeFulfillerIsCreated) {
    Http http(*laminar);
    FakeResponse response;
    BlockedOutputStream* out = response.stream.get();
    EmptyRequestStream requestBody;
    kj::HttpHeaders headers(HttpTest::headerTable(http));
    headers.add("Accept", "text/event-stream");

    // Hold the initial status message, so that the peer is registered in
    // Http::eventPeers but writeEvents() has not created a fulfiller for it yet
    out->holdFirstWrite = true;
    auto req = static_cast<kj::HttpService&>(http).request(
        kj::HttpMethod::GET, "/", headers, requestBody, response);

    // Notifying an event in this window used to dereference the null fulfiller
    http.notifyEvent("{\"type\":\"job_queued\",\"data\":{\"name\":\"foo\"}}", "foo");

    out->release->fulfill();
    out->release = nullptr;
    for(int i = 0; i < 100 && out->written.find("job_queued") == std::string::npos; ++i)
        ioContext->waitScope.poll();

    // the event was buffered and must be delivered once the stream is writable
    EXPECT_NE(std::string::npos, out->written.find("\"type\":\"status\""));
    EXPECT_NE(std::string::npos, out->written.find("job_queued"));
}
