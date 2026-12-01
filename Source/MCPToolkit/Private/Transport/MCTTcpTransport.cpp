// Copyright (c) 2025 Alemdar Labs Ltd. All Rights Reserved.

#include "Transport/MCTTcpTransport.h"
#include "MCTModule.h"

#include "Async/Async.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"

namespace MCPToolkit::Transport
{
// Legacy clients read a single port per project. Serialize replacement and
// compare-before-remove across editor processes sharing that directory.
bool PublishPort(const FString& Path, int32 Port)
{
	FSystemWideCriticalSection Lock(TEXT("MCPToolkitPortDiscovery"), FTimespan::FromSeconds(2));
	if (!Lock.IsValid()) return false;
	const FString Temp = Path + TEXT(".tmp");
	return FFileHelper::SaveStringToFile(FString::FromInt(Port), *Temp)
		&& IFileManager::Get().Move(*Path, *Temp);
}

void RemovePublishedPort(const FString& Path, int32 Port)
{
	FSystemWideCriticalSection Lock(TEXT("MCPToolkitPortDiscovery"), FTimespan::FromSeconds(2));
	FString Current;
	if (Lock.IsValid() && FFileHelper::LoadFileToString(Current, *Path) && Current == FString::FromInt(Port))
		IFileManager::Get().Delete(*Path);
}

uint32 FMCTTcpTransport::Run(int32 ServerPort, const FMCTTcpTransportCallbacks& InCallbacks)
{
	UE_LOG(LogMCT, Log, TEXT("MCTExport TCP Server thread started on port %d"), ServerPort);

	ISocketSubsystem* SocketSubsystem = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (!SocketSubsystem)
	{
		UE_LOG(LogMCT, Error, TEXT("Failed to get socket subsystem"));
		return 1;
	}

	ListenerSocket = SocketSubsystem->CreateSocket(NAME_Stream, TEXT("MCTTcpServer"), false);
	if (!ListenerSocket)
	{
		UE_LOG(LogMCT, Error, TEXT("Failed to create listener socket"));
		return 1;
	}

	ListenerSocket->SetReuseAddr(false);
	ListenerSocket->SetNoDelay(true);

	FIPv4Address LocalAddress;
	FIPv4Address::Parse(TEXT("127.0.0.1"), LocalAddress);
	TSharedRef<FInternetAddr> Addr = SocketSubsystem->CreateInternetAddr();
	Addr->SetIp(LocalAddress.Value);
	Addr->SetPort(ServerPort);

	if (!ListenerSocket->Bind(*Addr))
	{
		UE_LOG(LogMCT, Error, TEXT("Failed to bind to port %d"), ServerPort);
		SocketSubsystem->DestroySocket(ListenerSocket);
		ListenerSocket = nullptr;
		return 1;
	}

	if (!ListenerSocket->Listen(8))
	{
		UE_LOG(LogMCT, Error, TEXT("Failed to listen on socket"));
		SocketSubsystem->DestroySocket(ListenerSocket);
		ListenerSocket = nullptr;
		return 1;
	}

	UE_LOG(LogMCT, Log, TEXT("MCTExport TCP Server listening on 127.0.0.1:%d"), ServerPort);
	if (InCallbacks.OnListening)
	{
		InCallbacks.OnListening();
	}

	while (!InCallbacks.IsStopRequested || !InCallbacks.IsStopRequested())
	{
		bool bHasPendingConnection = false;
		if (ListenerSocket->WaitForPendingConnection(bHasPendingConnection, FTimespan::FromMilliseconds(100)))
		{
			if (bHasPendingConnection)
			{
				TSharedRef<FInternetAddr> RemoteAddress = SocketSubsystem->CreateInternetAddr();
				FSocket* ClientSocket = ListenerSocket->Accept(*RemoteAddress, TEXT("MCTExportClient"));

				if (ClientSocket)
				{
					UE_LOG(LogMCT, Verbose, TEXT("Client connected"));
					ActiveClientConnections.Increment();
					Async(EAsyncExecution::ThreadPool, [this, ClientSocket, SocketSubsystem, InCallbacks]()
					{
						HandleClientConnection(ClientSocket, InCallbacks);
						SocketSubsystem->DestroySocket(ClientSocket);
						ActiveClientConnections.Decrement();
					});
				}
			}
		}
	}

	if (InCallbacks.OnStopped)
	{
		InCallbacks.OnStopped();
	}

	if (ListenerSocket)
	{
		SocketSubsystem->DestroySocket(ListenerSocket);
		ListenerSocket = nullptr;
	}

	while (ActiveClientConnections.GetValue() > 0)
	{
		FPlatformProcess::Sleep(0.01f);
	}


	UE_LOG(LogMCT, Log, TEXT("MCTExport TCP Server stopped"));
	return 0;
}

void FMCTTcpTransport::HandleClientConnection(FSocket* ClientSocket, const FMCTTcpTransportCallbacks& InCallbacks)
{
	if (!ClientSocket)
	{
		return;
	}

	int32 ActualSize = 0;
	ClientSocket->SetReceiveBufferSize(65536, ActualSize);

	TArray<uint8> RecvBuffer;
	RecvBuffer.SetNumZeroed(65536);

	int32 BytesRead = 0;
	ClientSocket->Wait(ESocketWaitConditions::WaitForRead, FTimespan::FromSeconds(5.0));

	if (ClientSocket->Recv(RecvBuffer.GetData(), RecvBuffer.Num(), BytesRead))
	{
		if (BytesRead > 0)
		{
			FString JsonCommand = FString(UTF8_TO_TCHAR(reinterpret_cast<const char*>(RecvBuffer.GetData())));
			JsonCommand = JsonCommand.Left(BytesRead);

			UE_LOG(LogMCT, Verbose, TEXT("Received command: %s"), *JsonCommand.Left(200));

			const FString Response = InCallbacks.ProcessCommand ? InCallbacks.ProcessCommand(JsonCommand) : TEXT("{\"success\":false,\"error\":\"TCP transport command callback is not configured\"}");
			FTCHARToUTF8 Converter(*Response);
			int32 BytesSent = 0;
			ClientSocket->Send(reinterpret_cast<const uint8*>(Converter.Get()), Converter.Length(), BytesSent);

			UE_LOG(LogMCT, Verbose, TEXT("Sent response: %d bytes"), BytesSent);
		}
	}
	else
	{
		UE_LOG(LogMCT, Warning, TEXT("Failed to receive data from client"));
	}
}
}
