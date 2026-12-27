#include "gtest/gtest.h"
#include "Operations/Operation_Record.h"
#include <memory>

using namespace EmbeddedIOServices;
using namespace OperationArchitecture;
using namespace EmbeddedIOOperations;

namespace
{
	class Timer final : public ITimerService
	{
	public:
		tick_t now = 0;
		tick_t next = 0;
		tick_t GetTick() override { return now; }
		tick_t GetTicksPerSecond() override { return 1000; }
		void ScheduleCallBack(tick_t tick) override { next = tick; }
		void Interrupt(tick_t tick) { now = tick; ReturnCallBack(); }
		size_t Pending() const { return _taskMap.size(); }
	};

	class Source final : public Operation<float>
	{
	public:
		float Execute() override { return ++samples; }
		unsigned samples = 0;
	};

	class Operation_RecordTests : public testing::Test
	{
	protected:
		Timer timer;
		Source *source = new Source;
	};

	TEST_F(Operation_RecordTests, ConfigAndSampleOnExecute)
	{
		ServiceRegistry services;
		services.Register<ITimerService>(&timer);
		OperationFactory factory;
		factory.Register(5, source);
		alignas(uint32_t) uint8_t config[12]{};
		void *cursor = config;
		size_t written = 0, read = 0;
		Config::AssignAndOffset<float>(cursor, written, 0);
		Config::AssignAndOffset<uint16_t>(cursor, written, 8);
		Config::AssignAndOffset<uint32_t>(cursor, written, 5);
		std::unique_ptr<AbstractOperation> recorder(Operation_Record<float>::Create(config, read, &services, &factory));
		EXPECT_EQ(written, read);
		timer.Interrupt(10);
		auto record = recorder->Execute<Record<float>>();
		EXPECT_EQ(1, record.Last);
		EXPECT_FLOAT_EQ(1, record.Frames[1].State);
		EXPECT_EQ(10, record.Frames[1].Tick);
		timer.Interrupt(20);
		record = recorder->Execute<Record<float>>();
		EXPECT_EQ(2, record.Last);
		EXPECT_FLOAT_EQ(2, record.Frames[2].State);
		EXPECT_EQ(20, record.Frames[2].Tick);
		EXPECT_EQ(0u, timer.Pending());
	}

	TEST_F(Operation_RecordTests, TimerSamplesWithoutExecuteAndWrapsHistory)
	{
		{
			Operation_Record<float> recorder(&timer, source, 0.010F, 3);
			timer.Interrupt(0);
			EXPECT_EQ(10u, timer.next);
			timer.Interrupt(10);
			timer.Interrupt(20);
			timer.Interrupt(30);
			timer.Interrupt(40);
			EXPECT_EQ(50u, timer.next);
			const auto record = recorder.Execute();
			EXPECT_EQ(1, record.Last);
			EXPECT_TRUE(record.Frames[1].Valid);
			EXPECT_EQ(40u, record.Frames[1].Tick);
			EXPECT_FLOAT_EQ(4, record.Frames[1].State);
			EXPECT_EQ(30u, record.Frames[0].Tick);
			EXPECT_EQ(20u, record.Frames[2].Tick);
			EXPECT_EQ(1, recorder.Execute().Last);
			EXPECT_EQ(4u, source->samples);
			EXPECT_EQ(1u, timer.Pending());
		}
		timer.Interrupt(50);
		EXPECT_EQ(0u, timer.Pending());
	}

	TEST_F(Operation_RecordTests, SkipsMissedPeriodsAndKeepsPhase)
	{
		{
			Operation_Record<float> recorder(&timer, source, 0.010F, 8);
			timer.Interrupt(21);
			EXPECT_EQ(30u, timer.next);
			timer.Interrupt(45);
			EXPECT_EQ(50u, timer.next);
			timer.Interrupt(60);
			EXPECT_EQ(70u, timer.next);
			const auto record = recorder.Execute();
			EXPECT_EQ(3, record.Last);
			EXPECT_EQ(21u, record.Frames[1].Tick);
			EXPECT_EQ(45u, record.Frames[2].Tick);
			EXPECT_EQ(60u, record.Frames[3].Tick);
			timer.now = 10;
			EXPECT_FALSE(recorder.Execute().Frames[3].Valid);
		}
		timer.Interrupt(70);
	}

	TEST_F(Operation_RecordTests, RecoversWhenTheTimerDropsAnInitialOrRepeatRequest)
	{
		Task other([] {});
		auto fillQueue = [&] {
			for (unsigned i = 0; i < 8; ++i)
				timer.ScheduleTask(&other, 100);
		};
		fillQueue();
		{
			Operation_Record<float> recorder(&timer, source, 0.010F, 4);
			timer.Interrupt(0);
			EXPECT_EQ(0u, recorder.Execute().Last);
			timer.Interrupt(0);
			fillQueue();
			timer.Interrupt(10);
			EXPECT_EQ(1u, recorder.Execute().Last);
			timer.Interrupt(20);
			EXPECT_EQ(2u, source->samples);
			EXPECT_EQ(30u, timer.next);
		}
		timer.Interrupt(100);
		EXPECT_EQ(0u, timer.Pending());
	}

	TEST_F(Operation_RecordTests, WrapsTimerAndRetiresBeforeFirstInterrupt)
	{
		timer.now = 0xfffffff0u;
		{
			Operation_Record<float> recorder(&timer, source, 0.010F, 8);
			timer.Interrupt(0xfffffffau);
			EXPECT_EQ(4u, timer.next);
			timer.Interrupt(4);
			const auto record = recorder.Execute();
			EXPECT_EQ(2, record.Last);
			EXPECT_TRUE(record.Frames[1].Valid);
			EXPECT_EQ(4u, record.Frames[2].Tick);
		}
		{ Operation_Record<float> unused(&timer, new Source, 0.010F, 8); }
		timer.Interrupt(14);
		EXPECT_EQ(0u, timer.Pending());
	}
}
