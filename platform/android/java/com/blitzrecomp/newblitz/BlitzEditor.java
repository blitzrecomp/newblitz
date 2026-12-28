package com.blitzrecomp.newblitz;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;

/**
 * Up while the Roster Editor is open (BlitzActivity.keepRunning): the game serves the editor's page, and behind the browser
 * Android would freeze it. Does nothing itself. Its notification goes back to the game.
 */
public class BlitzEditor extends Service {
    @Override public IBinder onBind(Intent intent) { return null; }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel("editor", "Roster Editor", NotificationManager.IMPORTANCE_LOW));
        Intent back = getPackageManager().getLaunchIntentForPackage(getPackageName());
        Notification.Builder b = new Notification.Builder(this, "editor").setContentTitle("Roster Editor is open")
                .setContentText("Tap to go back to the game").setSmallIcon(android.R.drawable.ic_menu_edit).setOngoing(true);
        if (back != null) b.setContentIntent(PendingIntent.getActivity(this, 0, back, PendingIntent.FLAG_IMMUTABLE));
        if (Build.VERSION.SDK_INT >= 34) startForeground(2, b.build(), ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        else startForeground(2, b.build());
        return START_NOT_STICKY;  // the game gone: nothing to keep
    }

    @Override public void onTaskRemoved(Intent root) { stopSelf(); }
}
