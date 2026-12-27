#include "Operations/Operation.h"
#include "ServiceRegistry.h"
#include "Operations/OperationFactory.h"
#include "Record.h"
#include "Config.h"
#include <atomic>
#include <memory>

#ifndef OPERATION_RECORD_H
#define OPERATION_RECORD_H
namespace EmbeddedIOOperations
{
	template<typename state_t>
	class Operation_Record : public OperationArchitecture::Operation<Record<state_t>>
	{
	protected:
		EmbeddedIOServices::ITimerService * const _timerService;
		OperationArchitecture::AbstractOperation * const _sampleOperation;
		Record<state_t> _record;
		const EmbeddedIOServices::tick_t _sampleRateTicks;

		// The timer owns each one-shot callback. An outstanding callback can
		// outlive the recorder, so detach its target on teardown.
		struct Sampling
		{
			Operation_Record *volatile target;
			EmbeddedIOServices::tick_t deadline;
		};
		std::shared_ptr<Sampling> _sampling;

		void ScheduleSample()
		{
			_timerService->ScheduleCallBack([sampling = _sampling]() {
				if (auto *target = sampling->target)
					target->SampleOnInterval();
			}, _sampling->deadline);
		}

		void SampleOnInterval()
		{
			Sample();
			// Stay on the original grid, skipping missed periods across tick wrap.
			const auto now = _timerService->GetTick();
			const auto elapsed = now - _sampling->deadline;
			_sampling->deadline = now + (_sampleRateTicks - elapsed % _sampleRateTicks);
			ScheduleSample();
		}

	public:
		// The serialized sampleRate is a period in seconds. Zero samples on Execute.
		Operation_Record(EmbeddedIOServices::ITimerService *timerService, OperationArchitecture::AbstractOperation *sampleOperation, float sampleRate, uint16_t length) :
			_timerService(timerService),
			_sampleOperation(sampleOperation),
			_record(length, timerService->GetTicksPerSecond()),
			_sampleRateTicks(sampleRate > 0 ? sampleRate * _record.TicksPerSecond : 0)
		{
			if (_sampleRateTicks && _record.Length && _record.Frames)
			{
				_sampling = std::make_shared<Sampling>();
				_sampling->target = this;
				_sampling->deadline = _timerService->GetTick() + _sampleRateTicks;
				ScheduleSample();
			}
		}

		~Operation_Record() override
		{
			if (_sampling)
				_sampling->target = nullptr;
			delete _sampleOperation;
			free(_record.Frames);
		}

		Record<state_t> Execute() override
		{
			if (!_record.Length || !_record.Frames)
				return _record;

			const auto index = _record.Last;
			std::atomic_signal_fence(std::memory_order_acquire);
			const auto last = _record.Frames[index];
			if (last.Valid && EmbeddedIOServices::ITimerService::TickLessThanTick(_timerService->GetTick(), last.Tick))
			{
				for (frameindex_t i = 0; i < _record.Length; ++i)
					_record.Frames[i].Valid = false;
			}

			if (!_sampleRateTicks)
				Sample();
			else if (_sampling.use_count() == 1)
			{
				// A full timer queue drops the callback and its reference.
				_sampling->deadline = _timerService->GetTick() + _sampleRateTicks;
				ScheduleSample();
			}

			return _record;
		}

		void Sample()
		{
			const frameindex_t last = (_record.Last + 1) % _record.Length;
			_record.Frames[last].State = _sampleOperation->Execute<state_t>();
			_record.Frames[last].Tick = _timerService->GetTick();
			_record.Frames[last].Valid = true;
			std::atomic_signal_fence(std::memory_order_release);
			_record.Last = last;
		}

		static OperationArchitecture::AbstractOperation *Create(const void *config, size_t &sizeOut, const ServiceRegistry *serviceRegistry, OperationArchitecture::OperationFactory *factory)
		{
			const float sampleRate = OperationArchitecture::Config::CastAndOffset<float>(config, sizeOut);
			const uint16_t length = OperationArchitecture::Config::CastAndOffset<uint16_t>(config, sizeOut);

			size_t size = 0;
			//we own this operation now. Operation_Record must delete it
			OperationArchitecture::AbstractOperation *sampleOperation = factory->Create(config, size);
			OperationArchitecture::Config::OffsetConfig(config, sizeOut, size);

			return new Operation_Record(serviceRegistry->TryGet<EmbeddedIOServices::ITimerService>(), sampleOperation, sampleRate, length);
		}
	};
}
#endif
