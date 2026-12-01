// SPDX-License-Identifier: Apache-2.0

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "btop_config.hpp"
#include "btop_shared.hpp"

namespace {

	using Proc::proc_info;

	proc_info make_proc(const size_t pid, const uint64_t ppid, std::string name,
						std::string cmd = "") {
		proc_info p;
		p.pid = pid;
		p.ppid = ppid;
		p.name = std::move(name);
		p.cmd = std::move(cmd);
		p.state = 'S';
		return p;
	}

	proc_info* find_pid(std::vector<proc_info>& procs, const size_t pid) {
		for (auto& p : procs)
			if (p.pid == pid) return &p;
		return nullptr;
	}

	class BrowserGroupTest : public testing::Test {
	protected:
		bool old_enabled{};
		std::string old_names{};

		void SetUp() override {
			old_enabled = Config::getB("proc_browser_group");
			old_names = Config::getS("proc_browser_group_names");
		}

		void TearDown() override {
			Config::set("proc_browser_group", old_enabled);
			Config::set("proc_browser_group_names", old_names);
		}
	};

} // namespace

TEST(BrowserGroup, config_defaults_registered) {
	EXPECT_TRUE(Config::getB("proc_browser_group"));
	EXPECT_FALSE(Config::getS("proc_browser_group_names").empty());

	const std::string written = Config::current_config();
	EXPECT_NE(written.find("proc_browser_group = true"), std::string::npos);
	EXPECT_NE(written.find("proc_browser_group_names = \""), std::string::npos);
}

TEST_F(BrowserGroupTest, groups_children_under_topmost_browser) {
	std::vector<proc_info> procs{
		make_proc(100, 1, "chrome", "/usr/bin/chrome"),
		make_proc(200, 100, "chrome", "/usr/bin/chrome --type=renderer"),
		make_proc(300, 200, "chrome", "/usr/bin/chrome --type=utility"),
		make_proc(400, 1, "bash", "/bin/bash"),
	};

	EXPECT_EQ(Proc::group_browser_procs(procs, false, false), 2);

	const auto* top = find_pid(procs, 100);
	ASSERT_NE(top, nullptr);
	EXPECT_EQ(top->grouped_count, 2u);
	EXPECT_FALSE(top->filtered);
	EXPECT_FALSE(top->grouped);

	for (const size_t pid : {200u, 300u}) {
		const auto* member = find_pid(procs, pid);
		ASSERT_NE(member, nullptr);
		EXPECT_TRUE(member->filtered);
		EXPECT_TRUE(member->grouped);
		EXPECT_EQ(member->grouped_count, 0u);
	}

	const auto* other = find_pid(procs, 400);
	ASSERT_NE(other, nullptr);
	EXPECT_FALSE(other->filtered);
	EXPECT_EQ(other->grouped_count, 0u);
}

TEST_F(BrowserGroupTest, detects_browsers_by_command_basename) {
	// Firefox content processes report a completely different process name
	std::vector<proc_info> procs{
		make_proc(100, 1, "firefox", "/usr/lib/firefox/firefox"),
		make_proc(101, 100, "Web Content", "/usr/lib/firefox/firefox --contentproc --parentBuildID 1"),
		make_proc(102, 100, "WebExtensions", "/usr/lib/firefox/firefox --contentproc --childID 2"),
	};

	EXPECT_EQ(Proc::group_browser_procs(procs, false, false), 2);
	EXPECT_EQ(find_pid(procs, 100)->grouped_count, 2u);
	EXPECT_TRUE(find_pid(procs, 101)->filtered);
	EXPECT_TRUE(find_pid(procs, 102)->filtered);
}

TEST_F(BrowserGroupTest, sums_resources_of_hidden_members) {
	std::vector<proc_info> procs{
		make_proc(100, 1, "chrome"),
		make_proc(200, 100, "chrome"),
		make_proc(300, 100, "chrome"),
	};
	procs[0].cpu_p = 10.5;
	procs[0].cpu_c = 20.0;
	procs[0].mem = 1000;
	procs[0].threads = 5;
	procs[1].cpu_p = 5.25;
	procs[1].cpu_c = 4.0;
	procs[1].mem = 500;
	procs[1].threads = 3;
	//? A dead member is left out of the totals, like tree view aggregation does
	procs[2].state = 'X';
	procs[2].cpu_p = 99.0;
	procs[2].mem = 999;

	ASSERT_EQ(Proc::group_browser_procs(procs, false, false), 2);

	EXPECT_DOUBLE_EQ(procs[0].cpu_p, 15.75);
	EXPECT_DOUBLE_EQ(procs[0].cpu_c, 24.0);
	EXPECT_EQ(procs[0].mem, 1500u);
	EXPECT_EQ(procs[0].threads, 8u);
	EXPECT_TRUE(find_pid(procs, 200)->filtered);
	EXPECT_TRUE(find_pid(procs, 300)->filtered);
}

TEST_F(BrowserGroupTest, does_not_double_sum_without_fresh_values) {
	std::vector<proc_info> procs{
		make_proc(100, 1, "chrome"),
		make_proc(200, 100, "chrome"),
	};
	procs[0].cpu_p = 10.0;
	procs[0].mem = 100;
	procs[1].cpu_p = 5.0;
	procs[1].mem = 50;

	ASSERT_EQ(Proc::group_browser_procs(procs, false, false), 1);
	EXPECT_DOUBLE_EQ(procs[0].cpu_p, 15.0);

	//? Paused redraw (no fresh values): the aggregate must survive untouched
	EXPECT_EQ(Proc::group_browser_procs(procs, true, false), 1);
	EXPECT_DOUBLE_EQ(procs[0].cpu_p, 15.0);
	EXPECT_EQ(procs[0].mem, 150u);
	EXPECT_TRUE(find_pid(procs, 200)->filtered);

	//? Fresh collection rewrites each process's own values, then grouping sums them again
	procs[0].cpu_p = 10.0;
	procs[0].mem = 100;
	procs[1].cpu_p = 7.0;
	procs[1].mem = 60;
	EXPECT_EQ(Proc::group_browser_procs(procs, false, false), 1);
	EXPECT_DOUBLE_EQ(procs[0].cpu_p, 17.0);
	EXPECT_EQ(procs[0].mem, 160u);
}

TEST_F(BrowserGroupTest, repeated_calls_stay_idempotent) {
	std::vector<proc_info> procs{
		make_proc(100, 1, "firefox"),
		make_proc(101, 100, "firefox"),
		make_proc(102, 100, "firefox"),
	};

	for (int call = 0; call < 5; ++call) {
		EXPECT_EQ(Proc::group_browser_procs(procs, false, false), 2) << "call " << call;
		EXPECT_EQ(find_pid(procs, 100)->grouped_count, 2u) << "call " << call;
		EXPECT_TRUE(find_pid(procs, 101)->filtered) << "call " << call;
		EXPECT_TRUE(find_pid(procs, 102)->filtered) << "call " << call;
	}
}

TEST_F(BrowserGroupTest, keeps_families_apart) {
	//? A firefox started from inside chrome must not be absorbed into the chrome row
	std::vector<proc_info> procs{
		make_proc(100, 1, "chrome"),
		make_proc(201, 100, "chrome"),
		make_proc(202, 100, "chrome"),
		make_proc(300, 100, "firefox"),
		make_proc(301, 300, "firefox"),
	};

	EXPECT_EQ(Proc::group_browser_procs(procs, false, false), 3);
	EXPECT_EQ(find_pid(procs, 100)->grouped_count, 2u);
	EXPECT_EQ(find_pid(procs, 300)->grouped_count, 1u);
	EXPECT_FALSE(find_pid(procs, 100)->filtered);
	EXPECT_FALSE(find_pid(procs, 300)->filtered);
	EXPECT_TRUE(find_pid(procs, 201)->filtered);
	EXPECT_TRUE(find_pid(procs, 202)->filtered);
	EXPECT_TRUE(find_pid(procs, 301)->filtered);
}

TEST_F(BrowserGroupTest, does_not_group_single_process) {
	std::vector<proc_info> procs{
		make_proc(100, 1, "brave"),
		make_proc(200, 1, "bash"),
	};

	EXPECT_EQ(Proc::group_browser_procs(procs, false, false), 0);
	EXPECT_EQ(find_pid(procs, 100)->grouped_count, 0u);
	EXPECT_FALSE(find_pid(procs, 100)->filtered);
}

TEST_F(BrowserGroupTest, respects_user_filter_accounting) {
	std::vector<proc_info> procs{
		make_proc(100, 1, "chrome"),
		make_proc(200, 100, "chrome"),
		make_proc(300, 100, "chrome"),
	};
	//? The user filter already hides one member; it is counted in filter_found, not here
	procs[2].filtered = true;

	//? Only the member we hide ourselves is reported
	EXPECT_EQ(Proc::group_browser_procs(procs, false, false), 1);
	EXPECT_TRUE(find_pid(procs, 200)->filtered);
	EXPECT_TRUE(find_pid(procs, 200)->grouped);
	EXPECT_TRUE(find_pid(procs, 300)->filtered);
	EXPECT_FALSE(find_pid(procs, 300)->grouped);

	//? Turning the option off restores our rows but leaves the user filter alone
	Config::set("proc_browser_group", false);
	EXPECT_EQ(Proc::group_browser_procs(procs, false, false), 0);
	EXPECT_FALSE(find_pid(procs, 200)->filtered);
	EXPECT_FALSE(find_pid(procs, 200)->grouped);
	EXPECT_TRUE(find_pid(procs, 300)->filtered);
}

TEST_F(BrowserGroupTest, tree_mode_leaves_list_untouched) {
	std::vector<proc_info> procs{
		make_proc(100, 1, "chrome"),
		make_proc(200, 100, "chrome"),
	};

	ASSERT_EQ(Proc::group_browser_procs(procs, false, false), 1);
	EXPECT_EQ(Proc::group_browser_procs(procs, false, true), 0);
	EXPECT_FALSE(find_pid(procs, 100)->filtered);
	EXPECT_FALSE(find_pid(procs, 200)->filtered);
	EXPECT_EQ(find_pid(procs, 100)->grouped_count, 0u);
}

TEST_F(BrowserGroupTest, accepts_comma_separated_names) {
	Config::set("proc_browser_group_names", std::string{"chromium, vivaldi"});
	std::vector<proc_info> procs{
		make_proc(100, 1, "chromium"),
		make_proc(200, 100, "chromium"),
		make_proc(300, 1, "vivaldi"),
	};

	//? One hidden chromium child; the lone vivaldi instance has nothing to group
	EXPECT_EQ(Proc::group_browser_procs(procs, false, false), 1);
	EXPECT_EQ(find_pid(procs, 100)->grouped_count, 1u);
	EXPECT_EQ(find_pid(procs, 300)->grouped_count, 0u);
}

TEST_F(BrowserGroupTest, empty_names_disables_grouping) {
	Config::set("proc_browser_group_names", std::string{});
	std::vector<proc_info> procs{
		make_proc(100, 1, "chrome"),
		make_proc(200, 100, "chrome"),
	};

	EXPECT_EQ(Proc::group_browser_procs(procs, false, false), 0);
	EXPECT_FALSE(find_pid(procs, 100)->filtered);
	EXPECT_FALSE(find_pid(procs, 200)->filtered);
}
