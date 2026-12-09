// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
// If a copy of the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Modified for botw-recomp: same ring buffer and retire-marker scheme as Cemu's TCL.cpp,
// but waiting uses host condition variables instead of Cemu's guest scheduler and OSEvent.
#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/OS/libs/TCL/TCL.h"
#include "Cafe/HW/Latte/Core/LattePM4.h"
#include <condition_variable>
#include <thread>

namespace TCL
{
	static uint64 s_currentRetireMarker = 0;
	static uint32 s_retireMarkerAddr = 0;          // guest u64, written by the GPU (EVENT_WRITE_EOP)
	static std::mutex s_retireMutex;
	static std::condition_variable s_retireCv;
	static std::mutex s_submitMutex;

	static uint64 readRetireMarker()
	{
		if (!s_retireMarkerAddr) return 0;
		std::atomic_thread_fence(std::memory_order_acquire);
		return (uint64)*(uint64be*)(memory_base + s_retireMarkerAddr);
	}

	void TCLInit()
	{
		s_retireMarkerAddr = cafe::runtimeAlloc(16, 16);
		s_currentRetireMarker = 0;
	}

	// called from the GPU thread after an EOP timestamp event was written
	void TCLGPUNotifyNewRetirementTimestamp()
	{
		std::lock_guard<std::mutex> lk(s_retireMutex);
		s_retireCv.notify_all();
	}

	int TCLTimestamp(TCLTimestampId id, uint64be* timestampOut)
	{
		*timestampOut = id == TCLTimestampId::TIMESTAMP_LAST_BUFFER_RETIRED ? readRetireMarker() : 0;
		return 0;
	}

	int TCLWaitTimestamp(TCLTimestampId id, uint64 waitTs, uint64 /*timeout*/)
	{
		if (id != TCLTimestampId::TIMESTAMP_LAST_BUFFER_RETIRED) return 0;
		std::unique_lock<std::mutex> lk(s_retireMutex);
		while (readRetireMarker() < waitTs)
			s_retireCv.wait_for(lk, std::chrono::milliseconds(2));
		return 0;
	}

	static constexpr uint32 TCL_RING_BUFFER_SIZE = 4096; // in U32s
	static std::atomic<uint32> tclRingBufferA[TCL_RING_BUFFER_SIZE];
	static std::atomic<uint32> tclRingBufferA_readIndex{0};
	static std::atomic<uint32> tclRingBufferA_writeIndex{0};

	// GPU code calls this to grab the next command word
	bool TCLGPUReadRBWord(uint32& cmdWord)
	{
		uint32 readIndex = tclRingBufferA_readIndex.load(std::memory_order::relaxed);
		uint32 writeIndex = tclRingBufferA_writeIndex.load(std::memory_order::acquire);
		if (readIndex == writeIndex)
			return false;
		cmdWord = tclRingBufferA[readIndex].load(std::memory_order::relaxed);
		tclRingBufferA_readIndex.store((readIndex + 1) % TCL_RING_BUFFER_SIZE, std::memory_order::release);
		return true;
	}

	static void TCLWaitForRBSpace(uint32 numU32s)
	{
		uint32 writeIndex = tclRingBufferA_writeIndex.load(std::memory_order::relaxed);
		while (true)
		{
			uint32 readIndex = tclRingBufferA_readIndex.load(std::memory_order::acquire);
			uint32 distance = (readIndex + TCL_RING_BUFFER_SIZE - writeIndex) & (TCL_RING_BUFFER_SIZE - 1);
			if (writeIndex == readIndex)
				distance = TCL_RING_BUFFER_SIZE;
			if (distance >= numU32s + 1)
				break;
			std::this_thread::sleep_for(std::chrono::microseconds(500));
		}
	}

	static void TCLWriteCmd(uint32be* cmd, uint32 cmdLen)
	{
		uint32 writeIndex = tclRingBufferA_writeIndex.load(std::memory_order::relaxed);
		while (cmdLen > 0)
		{
			tclRingBufferA[writeIndex].store(*cmd, std::memory_order::relaxed);
			writeIndex = (writeIndex + 1) & (TCL_RING_BUFFER_SIZE - 1);
			cmd++;
			cmdLen--;
		}
		tclRingBufferA_writeIndex.store(writeIndex, std::memory_order::release);
	}

	#define EVENT_TYPE_TS 5
	static void TCLSubmitRetireMarker(bool triggerEventInterrupt)
	{
		s_currentRetireMarker++;
		uint32be cmd[6];
		cmd[0] = pm4HeaderType3(IT_EVENT_WRITE_EOP, 5);
		cmd[1] = (4 | (EVENT_TYPE_TS << 8));
		cmd[2] = s_retireMarkerAddr;
		cmd[3] = 0x40000000;
		if (triggerEventInterrupt)
			cmd[3] |= 0x2000000;
		cmd[4] = (uint32)s_currentRetireMarker;
		cmd[5] = (uint32)(s_currentRetireMarker >> 32);
		TCLWriteCmd(cmd, 6);
	}

	int TCLSubmitToRing(uint32be* cmd, uint32 cmdLen, betype<TCLSubmissionFlag>* controlFlags, uint64be* timestampValueOut)
	{
		std::lock_guard<std::mutex> lk(s_submitMutex);   // the game submits from several cores
		TCLSubmissionFlag flags = *controlFlags;
		TCLWaitForRBSpace(cmdLen + 6);
		TCLWriteCmd(cmd, cmdLen);
		TCLSubmitRetireMarker(!HAS_FLAG(flags, TCLSubmissionFlag::NO_MARKER_INTERRUPT));
		if (timestampValueOut)
			*timestampValueOut = s_currentRetireMarker;
		return 0;
	}

	COSModule* GetModule() { return nullptr; }
}
