// Copyright (c) 2025 Alemdar Labs Ltd. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "HAL/ThreadSafeCounter.h"
#include "Templates/Function.h"

class FSocket;

namespace MCPToolkit::Transport
{
bool PublishPort(const FString& Path, int32 Port);
void RemovePublishedPort(const FString& Path, int32 Port);

struct FMCTTcpTransportCallbacks
{
	TFunction<FString(const FString& JsonCommand)> ProcessCommand;
	TFunction<bool()> IsStopRequested;
	TFunction<void()> OnListening;
	TFunction<void()> OnStopped;
};

class FMCTTcpTransport
{
public:
	uint32 Run(int32 ServerPort, const FMCTTcpTransportCallbacks& InCallbacks);

	int32 GetActiveClientConnections() const { return ActiveClientConnections.GetValue(); }

private:
	void HandleClientConnection(FSocket* ClientSocket, const FMCTTcpTransportCallbacks& InCallbacks);

	FSocket* ListenerSocket = nullptr;
	FThreadSafeCounter ActiveClientConnections;
};
}
